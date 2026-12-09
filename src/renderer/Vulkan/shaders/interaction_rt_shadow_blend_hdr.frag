#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_nonuniform_qualifier : require

#define VK_PBR_BLEND_LAYER 1
#define VK_HDR_DOMAIN_MRT 1
#include "interaction_rt_shadow.glsl"
