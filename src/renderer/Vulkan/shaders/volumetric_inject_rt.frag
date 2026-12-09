#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require

// openQ4 Vulkan RT-coupled shadowed volumetric lighting (REN-09 + RT-13).
// Replaces shadow-map sampling with hardware VK_KHR_ray_query TLAS visibility
// so volumetric light shafts work in both Hybrid (Mode 1) and Path Traced (Mode 2)
// and even when r_useShadowMap == 0.
#define RT_SCENE_SET 7
#define RT_FRAGMENT_STAGE 1
#include "rt_common.glsl"
#define VOL_SHADOW_RT 1
#include "volumetric_inject.glsl"
