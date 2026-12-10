// Shadowed volumetric lighting (REN-09): the march of one light stage into
// the scattering target. The OpenGL twin is rbVolumetricInjectSource in
// src/renderer/draw_volumetric.cpp; keep the two in step.
//
// The pass draws post_fullscreen.vert's covering triangle into the target
// with a positive viewport, so gl_FragCoord.y counts rows the way the
// VK_Exec_CopyRender depth capture stores them: bottom-up, like OpenGL.
// Variants define VOL_SHADOW_PROJECTED or VOL_SHADOW_POINT.

layout(set = 0, binding = 0) uniform sampler2D uDepth;
layout(set = 1, binding = 0) uniform sampler2D uProjection;
layout(set = 2, binding = 0) uniform sampler2D uFalloff;

// Shared 128-byte push constant block of the interaction/shadow layouts:
// carries the true oriented/projected fog volume frustum planes and pass flags
// without crowding the 256-byte set-6 slice.
layout(push_constant) uniform VolumetricPushConstants {
    vec4 fogProjS;      // fog volume lightProject[0]
    vec4 fogProjT;      // fog volume lightProject[1]
    vec4 fogProjQ;      // fog volume lightProject[2]
    vec4 fogFalloffS;   // fog volume lightProject[3]
    vec4 fogPlane;      // fog volume top entering plane (outward normal)
    vec4 fogEdgeFade;   // xyz inverse UV edge fade per axis, w inverse top-plane fade distance
    vec4 flags;         // x: fogExtinction (>0 = fog pass), y: stageHasMatrix (>0.5)
    vec4 pad0;
} pc;

layout(std140, set = 6, binding = 0) uniform VolumetricBlock {
    mat4 clipToWorld;
    vec4 eye;           // xyz eye, w light limit
    vec4 forward;       // xyz view forward, w steps + march offset
    vec4 targetInfo;    // xy: 1 / scene size, z: divisor, w: 0
    vec4 params0;       // extinction, scattering (or fog extinction), anisotropy, max distance
    vec4 lightOrigin;   // xyz origin (or unit dir to light if parallel), w: 1 local / 0 parallel
    vec4 projS;
    vec4 projT;
    vec4 projQ;
    vec4 falloffS;
    vec4 lightColor;    // rgb stage colour (with fog albedo * fogIntensity in a fog pass)
    vec4 boundsMin;     // xyz overlap AABB min
    vec4 boundsMax;     // xyz overlap AABB max
} vol;

#if defined(VOL_SHADOW_PROJECTED) || defined(VOL_SHADOW_POINT)
layout(std140, set = 7, binding = 1) uniform VolumetricShadowBlock {
    vec4 row0[4];
    vec4 row1[4];
    vec4 row2[4];
    vec4 row3[4];
    vec4 atlasRects[4];
    vec4 splitDepths;
    vec4 depthBias;
    vec4 info;          // x cascade count, y 1 when a second block holds the
                        // global casters (PCSS GLOBAL pass), zw its uv offset
    vec4 point;         // x far, y bias
    vec4 pointOrigin;   // the origin the cube was rendered from
} vshadow;
#endif
#if defined(VOL_SHADOW_PROJECTED)
layout(set = 7, binding = 2) uniform sampler2D shadowRawMap;
#elif defined(VOL_SHADOW_POINT)
layout(set = 7, binding = 2) uniform samplerCube shadowRawMap;
#endif

layout(location = 0) out vec4 outColor;

float VolumeNoise(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void ClipHalfSpace(float a0, float da, inout float tNear, inout float tFar) {
    if (abs(da) < 1.0e-8) {
        if (a0 < 0.0) {
            tFar = -1.0;
        }
        return;
    }
    float tHit = -a0 / da;
    if (da > 0.0) {
        tNear = max(tNear, tHit);
    } else {
        tFar = min(tFar, tHit);
    }
}

float FogExitDistance(float fq, float fs, float ft, float ff, vec3 toLight, float maxDist) {
    float dq = dot(toLight, pc.fogProjQ.xyz);
    float ds = dot(toLight, pc.fogProjS.xyz);
    float dt_ = dot(toLight, pc.fogProjT.xyz);
    float df = dot(toLight, pc.fogFalloffS.xyz);
    float d = maxDist;
    if (ds < -1.0e-7) {
        d = min(d, -fs / ds);
    }
    if (dq - ds < -1.0e-7) {
        d = min(d, -(fq - fs) / (dq - ds));
    }
    if (dt_ < -1.0e-7) {
        d = min(d, -ft / dt_);
    }
    if (dq - dt_ < -1.0e-7) {
        d = min(d, -(fq - ft) / (dq - dt_));
    }
    if (df < -1.0e-7) {
        d = min(d, -ff / df);
    }
    if (df > 1.0e-7) {
        d = min(d, (1.0 - ff) / df);
    }
    return max(d, 0.0);
}

float ShadowVisibility(vec3 p, float viewDepth) {
#if defined(VOL_SHADOW_PROJECTED)
    int count = int(vshadow.info.x + 0.5);
    int first = 0;
    if (count > 1) {
        for (int s = 0; s < 3; s++) {
            if (s + 1 < count && viewDepth >= vshadow.splitDepths[s]) {
                first = s + 1;
            }
        }
    }
    vec4 p4 = vec4(p, 1.0);
    // The cascade of this depth first, then the coarser ones whose crop
    // still holds the point (the whole-light map is the last).
    for (int c = 0; c < 4; c++) {
        if (c < first) {
            continue;
        }
        if (c >= count) {
            break;
        }
        vec4 coord = vec4(dot(p4, vshadow.row0[c]), dot(p4, vshadow.row1[c]),
            dot(p4, vshadow.row2[c]), dot(p4, vshadow.row3[c]));
        if (coord.w <= 1.0e-6) {
            continue;
        }
        vec2 localUv = coord.xy / coord.w * 0.5 + 0.5;
        float depth = coord.z;
        if (localUv.x <= 0.0 || localUv.y <= 0.0 || localUv.x >= 1.0
                || localUv.y >= 1.0 || depth <= 0.0 || depth >= 1.0) {
            continue;
        }
        vec2 atlasUv = mix(vshadow.atlasRects[c].xy, vshadow.atlasRects[c].zw, localUv);
        float compareDepth = depth - vshadow.depthBias[c];
        float visible = compareDepth <= textureLod(shadowRawMap, atlasUv, 0.0).r ? 1.0 : 0.0;
        if (vshadow.info.y > 0.5) {
            visible *= compareDepth <= textureLod(shadowRawMap,
                atlasUv + vshadow.info.zw, 0.0).r ? 1.0 : 0.0;
        }
        return visible;
    }
    return 1.0;
#elif defined(VOL_SHADOW_POINT)
    vec3 v = p - vshadow.pointOrigin.xyz;
    float depth = length(v) / vshadow.point.x;
    if (depth <= 0.0 || depth >= 1.0) {
        return 1.0;
    }
    return depth - vshadow.point.y <= textureLod(shadowRawMap, v, 0.0).r ? 1.0 : 0.0;
#elif defined(VOL_SHADOW_RT)
    bool isLocal = vol.lightOrigin.w > 0.5;
    vec3 shadowDir;
    float tMax;
    if (isLocal) {
        vec3 delta = vol.lightOrigin.xyz - p;
        float dist = length(delta);
        if (dist <= 0.5) {
            return 1.0;
        }
        shadowDir = delta / dist;
        tMax = max(0.25, dist - 0.5);
    } else {
        shadowDir = RT_SafeNormalize(vol.lightOrigin.xyz);
        tMax = RT_PARALLEL_SHADOW_TMAX;
    }
    if (pc.flags.z > 0.5) {
        if (pc.flags.y <= 0.5) {
            tMax = RT_LightVolumeShadowTMax(vol.projS, vol.projT, vol.falloffS, p, shadowDir, tMax);
        } else {
            // Stage texture matrix replaces projS/projT: falloffS slab is always valid; for
            // non-fog lights also clip to the light's world AABB (fog passes use light∩fog AABB).
            float f0 = dot(vec4(p, 1.0), vol.falloffS);
            float df = dot(shadowDir, vol.falloffS.xyz);
            float tClip = tMax;
            if (abs(df) > 1.0e-9) {
                float bound = df > 0.0 ? 1.0 : 0.0;
                tClip = min(tClip, (bound - f0) / df);
            }
            if (pc.flags.x <= 0.0) {
                vec3 signS = mix(vec3(1.0), vec3(-1.0), lessThan(shadowDir, vec3(0.0)));
                vec3 safeS = mix(shadowDir, signS * 1.0e-6, lessThan(abs(shadowDir), vec3(1.0e-6)));
                vec3 invS = 1.0 / safeS;
                vec3 tb0 = (vol.boundsMin.xyz - p) * invS;
                vec3 tb1 = (vol.boundsMax.xyz - p) * invS;
                vec3 tExitV = max(tb0, tb1);
                tClip = min(tClip, min(tExitV.x, min(tExitV.y, tExitV.z)));
            }
            tMax = max(tClip, 0.3);
        }
    }
    return RT_TraceShadowVisibilityFast(p, shadowDir, 0.25, tMax, RT_SHADOW_MASK);
#else
    return 1.0;
#endif
}

void main() {
    // Sample the exact scene texel center so half-res nearest depth never
    // sits on a pixel boundary between neighboring texels.
    vec2 sceneUV = clamp((floor(gl_FragCoord.xy) * vol.targetInfo.z + 0.5) * vol.targetInfo.xy,
        vec2(0.0), vec2(1.0));
    float sceneDepth = textureLod(uDepth, sceneUV, 0.0).r;
    float clampedDepth = min(sceneDepth, 0.99999);
    vec4 world = vol.clipToWorld * vec4(sceneUV * 2.0 - 1.0, clampedDepth * 2.0 - 1.0, 1.0);
    float invW = abs(world.w) > 1.0e-6 ? (1.0 / world.w) : 1.0e6;
    vec3 ray = world.xyz * invW - vol.eye.xyz;
    float sceneDistance = length(ray);
    vec3 dir = ray / max(sceneDistance, 1.0e-4);
    if (sceneDepth >= 0.99999) {
        sceneDistance = vol.params0.w;
    }
    float tEnd = min(sceneDistance, vol.params0.w);
    vec3 signD = mix(vec3(1.0), vec3(-1.0), lessThan(dir, vec3(0.0)));
    vec3 safeDir = mix(dir, signD * 1.0e-6, lessThan(abs(dir), vec3(1.0e-6)));
    vec3 inv = 1.0 / safeDir;
    vec3 t0 = (vol.boundsMin.xyz - vol.eye.xyz) * inv;
    vec3 t1 = (vol.boundsMax.xyz - vol.eye.xyz) * inv;
    vec3 tn = min(t0, t1);
    vec3 tf = max(t0, t1);
    float tNear = max(max(tn.x, tn.y), max(tn.z, 0.0));
    float tFar = min(min(tf.x, tf.y), min(tf.z, tEnd));
    if (tFar <= tNear) {
        discard;
    }

    // Analytically clip the march interval to the light's true frustum planes
    // so narrow spotlights concentrate all steps inside the cone and pixels
    // outside the frustum discard before entering the loop.
    vec4 eye4 = vec4(vol.eye.xyz, 1.0);
    float lq0 = dot(eye4, vol.projQ);
    float ldq = dot(dir, vol.projQ.xyz);
    float ls0 = dot(eye4, vol.projS);
    float lds = dot(dir, vol.projS.xyz);
    float lt0 = dot(eye4, vol.projT);
    float ldt = dot(dir, vol.projT.xyz);
    float lf0 = dot(eye4, vol.falloffS);
    float ldf = dot(dir, vol.falloffS.xyz);

    ClipHalfSpace(lq0 - 1.0e-5, ldq, tNear, tFar);
    ClipHalfSpace(lf0, ldf, tNear, tFar);
    ClipHalfSpace(1.0 - lf0, -ldf, tNear, tFar);
    bool stageHasMatrix = pc.flags.y > 0.5;
    if (!stageHasMatrix) {
        ClipHalfSpace(ls0, lds, tNear, tFar);
        ClipHalfSpace(lq0 - ls0, ldq - lds, tNear, tFar);
        ClipHalfSpace(lt0, ldt, tNear, tFar);
        ClipHalfSpace(lq0 - lt0, ldq - ldt, tNear, tFar);
    }
    if (tFar <= tNear) {
        discard;
    }

    // A fog pass clips to the fog volume's exact oriented/projected frustum
    // and tracks both eye-to-sample and light-to-sample fog extinction.
    float fogExtinction = pc.flags.x;
    float tFogNear = 0.0;
    float fq0 = 0.0, fdq = 0.0;
    float fs0 = 0.0, fds = 0.0;
    float ft0 = 0.0, fdt = 0.0;
    float ff0 = 0.0, fdf = 0.0;
    float fp0 = 0.0, fdp = 0.0;
    if (fogExtinction > 0.0) {
        fq0 = dot(eye4, pc.fogProjQ);
        fdq = dot(dir, pc.fogProjQ.xyz);
        fs0 = dot(eye4, pc.fogProjS);
        fds = dot(dir, pc.fogProjS.xyz);
        ft0 = dot(eye4, pc.fogProjT);
        fdt = dot(dir, pc.fogProjT.xyz);
        ff0 = dot(eye4, pc.fogFalloffS);
        fdf = dot(dir, pc.fogFalloffS.xyz);
        fp0 = -dot(eye4, pc.fogPlane);
        fdp = -dot(dir, pc.fogPlane.xyz);

        float fNear = 0.0;
        float fFar = tEnd;
        ClipHalfSpace(fq0 - 1.0e-5, fdq, fNear, fFar);
        ClipHalfSpace(fs0, fds, fNear, fFar);
        ClipHalfSpace(fq0 - fs0, fdq - fds, fNear, fFar);
        ClipHalfSpace(ft0, fdt, fNear, fFar);
        ClipHalfSpace(fq0 - ft0, fdq - fdt, fNear, fFar);
        ClipHalfSpace(ff0, fdf, fNear, fFar);
        ClipHalfSpace(1.0 - ff0, -fdf, fNear, fFar);
        if (pc.fogEdgeFade.w > 0.0) {
            ClipHalfSpace(fp0, fdp, fNear, fFar);
        }
        tFogNear = fNear;
        tNear = max(tNear, fNear);
        tFar = min(tFar, fFar);
        if (tFar <= tNear) {
            discard;
        }
    }

    float steps = floor(vol.forward.w);
#if defined(VOL_SHADOW_RT)
    // Interval-adaptive RT step count paired with 64x64 Void-and-Cluster blue noise cuts
    // volumetric ray queries 2-4x on tight lights/corridors while staying smooth under bilateral blur.
    float rtSteps = clamp(ceil((tFar - tNear) / 28.0), 2.0, min(steps, 8.0));
    steps = min(steps, rtSteps);
    float jitter = fract(RT_FetchBlueNoise(uvec2(gl_FragCoord.xy)).x + fract(vol.forward.w));
#else
    float jitter = fract(VolumeNoise(gl_FragCoord.xy) + fract(vol.forward.w));
#endif
    float dt = (tFar - tNear) / max(steps, 1.0);
    float stepScale = dt * vol.params0.y;
    float limit = vol.eye.w;
    bool isLocal = vol.lightOrigin.w > 0.5;
    float g = vol.params0.z;
    float g2 = g * g;
    // Isotropic phase 0.25 (1/(4*pi) vs Lambertian 1/pi) times HG anisotropy.
    float parallelPhase = 0.25 * (1.0 - g2)
        / pow(max(1.0 + g2 - 2.0 * g * dot(vol.lightOrigin.xyz, dir), 1.0e-4), 1.5);
    float forward = dot(dir, vol.forward.xyz);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 16; i++) {
        if (float(i) >= steps) {
            break;
        }
        float t = tNear + (float(i) + jitter) * dt;
        float q = lq0 + t * ldq;
        vec2 projUv = vec2(ls0 + t * lds, lt0 + t * ldt) / q;
        float fall = lf0 + t * ldf;
        vec3 light = textureLod(uProjection, projUv, 0.0).rgb
            * textureLod(uFalloff, vec2(fall, 0.5), 0.0).rgb;
        if (light.r + light.g + light.b <= 0.0001) {
            continue;
        }
        float fq = 0.0, fs = 0.0, ft = 0.0, ff = 0.0;
        float fogFade = 1.0;
        if (fogExtinction > 0.0) {
            fq = fq0 + t * fdq;
            fs = fs0 + t * fds;
            ft = ft0 + t * fdt;
            ff = ff0 + t * fdf;
            vec3 fuv = vec3(fs / fq, ft / fq, ff);
            vec3 edge = min(fuv, vec3(1.0) - fuv) * pc.fogEdgeFade.xyz;
            float sideFade = smoothstep(0.0, 1.0, min(edge.x, min(edge.y, edge.z)));
            float topFade = smoothstep(0.0, 1.0, (fp0 + t * fdp) * pc.fogEdgeFade.w);
            fogFade = min(sideFade, topFade);
            if (fogFade <= 1.0e-4) {
                continue;
            }
        }
        vec3 p = vol.eye.xyz + dir * t;
        vec3 toLight;
        float lightDist;
        float phase;
        if (isLocal) {
            vec3 toL = vol.lightOrigin.xyz - p;
            float dist2 = dot(toL, toL);
            float invDist = inversesqrt(max(dist2, 1.0e-6));
            toLight = toL * invDist;
            lightDist = dist2 * invDist;
            float c = dot(toLight, dir);
            phase = 0.25 * (1.0 - g2) / pow(max(1.0 + g2 - 2.0 * g * c, 1.0e-4), 1.5);
        } else {
            toLight = vol.lightOrigin.xyz;
            lightDist = 1.0e5;
            phase = parallelPhase;
        }
        // P3-GPU-3: Evaluate phase, extinction, and fog attenuation BEFORE ShadowVisibility()
        // so negligible/extinguished march steps skip shadow rays and shadow-map taps completely!
        float preWeight = phase * exp(-vol.params0.x * t);
        if (fogExtinction > 0.0) {
            float lightInFog = FogExitDistance(fq, fs, ft, ff, toLight, lightDist);
            float eyeInFog = max(t - tFogNear, 0.0);
            float lightTrans = 0.65 * exp(-fogExtinction * lightInFog)
                + 0.35 * exp(-0.25 * fogExtinction * lightInFog);
            preWeight *= exp(-fogExtinction * eyeInFog) * lightTrans * fogFade;
        } else {
            preWeight *= smoothstep(0.0, 48.0, t);
        }
        vec3 stepContrib = light * preWeight;
        if (max(stepContrib.r, max(stepContrib.g, stepContrib.b)) * stepScale < 2.0e-4) {
            continue;
        }
        float visibility = ShadowVisibility(p, t * forward);
        if (visibility <= 0.0) {
            continue;
        }
        sum += stepContrib * visibility;
        if (limit > 0.0 && min(sum.r, min(sum.g, sum.b)) * stepScale > limit * 4.5) {
            break;
        }
    }
    // The light gathered along the ray as a share of the light's colour,
    // bounded per channel so increasing light is strictly monotonic.
    vec3 amount = sum * stepScale;
    if (limit > 0.0) {
        amount = limit * (vec3(1.0) - exp(-amount / limit));
    }
    outColor = vec4(amount * vol.lightColor.rgb, 0.0);
}
