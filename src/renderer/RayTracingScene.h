// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __RAYTRACING_SCENE_H__
#define __RAYTRACING_SCENE_H__

/*
===============================================================================

	Front-end beyond-view ray-tracing scene set (RT-02).

	Walks the active idRenderWorldLocal portal graph from the camera's area
	bounded by r_rtMaxPortalDepth and r_rtSceneRadius, snapshotting off-screen
	static world area surfaces, off-screen entity surfaces, off-screen lights,
	sky cubemap references, and map-wide Rule 6 light calibration statistics
	into frame memory without mutating game state or classic drawSurfs.

	Zero Vulkan headers: compiles cleanly across all renderer modules, and does
	zero work when r_rayTracing == 0 or ray tracing is unavailable.

===============================================================================
*/

struct srfTriangles_s;
class idMaterial;
class idImage;
struct viewDef_s;

struct rtSceneSurf_t {
	const struct srfTriangles_s *tri;
	const idMaterial *			material;
	const float *				shaderRegisters;
	float						modelMatrix[ 16 ];
	int							entityIndex;
	int							suppressSurfaceInViewID;
	int							allowSurfaceInViewID;
	int							suppressShadowInViewID;
	bool						noShadows;
	bool						noSelfShadow;
	bool						weaponDepthHack;
	bool						isDynamic;
	bool						isWorldStatic;
	bool						isSurfaceGui;
	bool						isShadowOnly;
	unsigned long long			geoKey;
};

struct rtSceneLight_t {
	idVec3						globalLightOrigin;
	idVec3						lightRadius;
	idPlane						lightProject[ 4 ];
	const idMaterial *			lightShader;
	const float *				shaderRegisters;
	idImage *					falloffImage;
	bool						pointLight;
	bool						parallel;
	bool						noShadows;
	bool						ambient;
	int							areaNum;
	int							lightDefIndex;
};

typedef struct rtSceneSet_s {
	rtSceneSurf_t *				extraSurfs;
	int							numExtraSurfs;
	int							maxExtraSurfs;

	rtSceneLight_t *			extraLights;
	int							numExtraLights;
	int							maxExtraLights;

	idImage *					skyCubeImage;
	float						skyColor[ 3 ];
	bool						hasSky;
	bool						hasPortalSky;

	// Automatic Rule 6 calibration statistics derived solely from this map's
	// active/nearby authored lights (no per-map hand-tuned tables).
	float						medianLightEnergy;
	float						ambientEnergyRatio;
	int							totalSampledLights;

	// RT-02 diagnostics
	int							visitedAreaCount;
	int							offscreenEntityCount;
	float						cpuBuildMsec;
} rtSceneSet_t;

bool R_RayTracing_IsActiveInFrontEnd( void );
void R_RayTracing_BuildSceneSet( struct viewDef_s *viewDef );

#endif /* !__RAYTRACING_SCENE_H__ */
