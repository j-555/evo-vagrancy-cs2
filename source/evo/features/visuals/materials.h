#pragma once
#include <string>
// material definitions ported from a local checkout.
// these run as colour overlays after opaque scenery. Ghost replaces its native
// early depth silhouette with colourless depth after scenery has rendered.
// never request
// a matching custom depth prepass: native and overlay shader/LOD variants
// can differ, leaving holes when a prepass equality test is assumed.
namespace Chams::Materials {
inline constexpr char textured_vmat[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
    shader = "csgo_character.vfx"
    F_DISABLE_Z_BUFFERING = 0
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1

	F_TRANSLUCENT = 1
	F_PAINT_VERTEX_COLORS = 1

    g_vColorTint = [1.0, 1.0, 1.0, 0.0]
    g_bFogEnabled = 0
    g_flMetalness = 0.000
    g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
    g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
    g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
    g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
} )";
inline constexpr char textured_vmat_invis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
    shader = "csgo_character.vfx"
    F_DISABLE_Z_BUFFERING = 1
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1

	F_TRANSLUCENT = 1
	F_PAINT_VERTEX_COLORS = 1

    g_vColorTint = [1.0, 1.0, 1.0, 0.0]
    g_bFogEnabled = 0
    g_flMetalness = 0.000
    g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
    g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
    g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
    g_tMetalness = resource:"materials/default/default_metal_tga_8fbc2820.vtex"
} )";
inline constexpr char flat_vmat[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_unlitgeneric.vfx"
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1
    g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
    g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
    g_tRoughness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
    g_tAmbientOcclusion = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
    g_tMetalness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
    F_RENDER_BACKFACES = 1
    F_DISABLE_Z_BUFFERING = 0
	F_PAINT_VERTEX_COLORS = 1
    F_TRANSLUCENT = 1
    F_BLEND_MODE = 1
    g_vColorTint = [1.0, 1.0, 1.0, 1.0]
} )";
inline constexpr char flat_vmat_invis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d}
format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
	shader = "csgo_unlitgeneric.vfx"
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1
    g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
    g_tNormal = resource:"materials/default/default_normal_tga_7652cb.vtex"
    g_tRoughness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
    g_tAmbientOcclusion = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
    g_tMetalness = resource:"materials/default/default_normal_tga_b3f4ec4c.vtex"
    F_RENDER_BACKFACES = 1
    F_DISABLE_Z_BUFFERING = 1
	F_PAINT_VERTEX_COLORS = 1
    F_TRANSLUCENT = 1
    F_BLEND_MODE = 1
    g_vColorTint = [1.0, 1.0, 1.0, 1.0]
} )";
inline constexpr char glow_vmat[] = R"(
	<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
	{
		"shader" = "csgo_effects.vfx"
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1
 
		 "g_tColor" = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
 
		 "g_tMask1" = resource:"materials/default/default_mask_tga_344101f8.vtex"
		 "g_tMask2" = resource:"materials/default/default_mask_tga_344101f8.vtex"
		 "g_tMask3" = resource:"materials/default/default_mask_tga_344101f8.vtex"
	 
		 "g_flColorBoost" = 20 
		 "g_flOpacityScale" = 0.6999999 
		 "g_flFresnelExponent" = 10 
		 "g_flFresnelFalloff" = 10 
		 "g_flFresnelMax" = 0
		 "g_flFresnelMin" = 1
	 
		 "F_ADDITIVE_BLEND" = 1
		 "F_BLEND_MODE" = 1
		 "F_TRANSLUCENT" = 1
		 "F_IGNOREZ" = 0
 
		 "F_DISABLE_Z_BUFFERING" = 0
	 
		 "F_RENDER_BACKFACES" = 0
	 
		 "g_vColorTint" = [1.00000, 1.00000, 1.00000]
	}
)";
inline constexpr char glow_vmat_invis[] = R"(
	<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
	{
		"shader" = "csgo_effects.vfx"
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1
 
		 "g_tColor" = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
 
		 "g_tMask1" = resource:"materials/default/default_mask_tga_344101f8.vtex"
		 "g_tMask2" = resource:"materials/default/default_mask_tga_344101f8.vtex"
		 "g_tMask3" = resource:"materials/default/default_mask_tga_344101f8.vtex"
	 
		 "g_flColorBoost" = 20 
		 "g_flOpacityScale" = 0.6999999 
		 "g_flFresnelExponent" = 10 
		 "g_flFresnelFalloff" = 10 
		 "g_flFresnelMax" = 0
		 "g_flFresnelMin" = 1
	 
		 "F_ADDITIVE_BLEND" = 1
		 "F_BLEND_MODE" = 1
		 "F_TRANSLUCENT" = 1
		 "F_IGNOREZ" = 1
 
		 "F_DISABLE_Z_BUFFERING" = 1
	 
		 "F_RENDER_BACKFACES" = 0
	 
		 "g_vColorTint" = [1.00000, 1.00000, 1.00000]
	}
)";
inline constexpr char ghost_vmat[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1
            F_DISABLE_Z_BUFFERING = 0
			F_ADDITIVE_BLEND = 1
			F_BLEND_MODE = 1               
			F_TRANSLUCENT = 1
            F_DEPTH_FEATHER = 0
            F_RENDER_BACKFACES = 0

            // Effects shaders otherwise attenuate opacity using map fog and
            // distance. Keep both ghost passes consistent as the camera moves.
            g_bFogEnabled = 0
            g_flFadeDistance = 1.0
            g_flFadeFalloff = 1.0
            g_flFadeMin = 1.0
            g_flFadeMax = 1.0

			g_flOpacityScale = 0.45
			g_flFresnelExponent = 0.75
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 0.0
			g_flFresnelMin = 1.0
			g_flToolsVisCubemapReflectionRoughness = 1.0
			g_flBeginMixingRoughness = 1.0

			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"

			g_vColorTint = [ 1.000000, 1.000000, 1.000000, 0 ]
		})";
inline constexpr char ghost_vmat_invis[] = R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
		{
			shader = "csgo_effects.vfx"
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1
			F_ADDITIVE_BLEND = 1
			F_BLEND_MODE = 1               
			F_TRANSLUCENT = 1
            F_DEPTH_FEATHER = 0
            F_RENDER_BACKFACES = 0

            // Effects shaders otherwise attenuate opacity using map fog and
            // distance. Keep both ghost passes consistent as the camera moves.
            g_bFogEnabled = 0
            g_flFadeDistance = 1.0
            g_flFadeFalloff = 1.0
            g_flFadeMin = 1.0
            g_flFadeMax = 1.0
			F_DISABLE_Z_BUFFERING = 1

			g_flOpacityScale = 0.45
			g_flFresnelExponent = 0.75
			g_flFresnelFalloff = 1.0
			g_flFresnelMax = 0.0
			g_flFresnelMin = 1.0
			g_flToolsVisCubemapReflectionRoughness = 1.0
			g_flBeginMixingRoughness = 1.0

			g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask1 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
			g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"

			g_vColorTint = [ 1.000000, 1.000000, 1.000000, 0 ]
		})";
// runtime KV3 uses installed shader parameters and bundled texture resources.
inline std::string Additional(int type,bool occluded)
{
    std::string result=R"(<!-- kv3 encoding:text:version{e21c7f3c-8a33-41c5-9977-a76d3a32aa0d} format:generic:version{7412167c-06e9-4698-aff2-e63eb59037e7} -->
{
    F_DISABLE_Z_PREPASS = 1
    F_DISABLE_Z_WRITE = 1
    F_TRANSLUCENT = 1
    g_bFogEnabled = 0
    g_vColorTint = [1.0, 1.0, 1.0, 1.0]
)";
    result+="    F_DISABLE_Z_BUFFERING = ";result+=occluded?"1\n":"0\n";
    if(type==5 || type==8) {
        result+=R"(
    shader = "csgo_character.vfx"
    F_PAINT_VERTEX_COLORS = 1
    g_tColor = resource:"materials/dev/primary_white_color_tga_21186c76.vtex"
    g_tAmbientOcclusion = resource:"materials/default/default_ao_tga_79a2e0d0.vtex"
    g_tNormal = resource:"materials/default/default_normal_tga_1b833b2a.vtex"
    g_tMetalness = resource:"materials/default/default_mask_tga_fde710a5.vtex"
    g_fTextureRoughnessBrightness = 0.08
    g_fTextureRoughnessContrast = 1.0
)";
        if(type==8) result+=R"(
    F_IRIDESCENCE = 1
    g_tIridescentThickness_Mask = resource:"materials/default/default_mask_tga_fde710a5.vtex"
    g_flIridescentFresnelStrength = 2.5
    g_flIridescentHueShift = 0.65
    g_flIridescentStrength = 1.2
)";
    } else if(type==6) result+=R"(
    shader = "csgo_effects.vfx"
    F_ADDITIVE_BLEND = 1
    F_BLEND_MODE = 1
    F_DEPTH_FEATHER = 0
    F_RENDER_BACKFACES = 0
    g_tColor = resource:"materials/default/default_mask_tga_fde710a5.vtex"
    g_tMask1 = resource:"materials/dev/gray_grid_8_color_tga_2bcb1c0a.vtex"
    g_tMask2 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
    g_tMask3 = resource:"materials/default/default_mask_tga_fde710a5.vtex"
    g_vMask1Scale = [1.0, 8.0]
    g_vMask1PanSpeed = [0.0, 0.3]
    g_flOpacityScale = 0.35
    g_flColorBoost = 3.0
    g_flFresnelExponent = 1.5
    g_flFresnelFalloff = 1.0
    g_flFresnelMin = 0.3
    g_flFresnelMax = 1.0
    g_flFadeMin = 1.0
    g_flFadeMax = 1.0
)";
    result+="}\n";return result;
}
}
