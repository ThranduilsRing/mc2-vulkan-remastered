#pragma once
//===========================================================================//
// File:	 gameos/render.hpp
//
// 3D rasterizer API
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"
#include "debug.hpp"
#include "types.hpp"
#include "video.hpp"
#include "sound.hpp"
#include "localization.hpp"
#include "font.hpp"
#include "memory.hpp"
#include "input.hpp"
#include "time.hpp"
#include "registry.hpp"
#include "net_status.hpp"
#include "utility.hpp"

#pragma pack(push,4)

//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// *************************	 3D Rasterizer API	  ************************* //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
//
//
// Alpha blending can be quite confusing - so we provide a limited number of useful modes.
//
// OneZero has alpha blending disabled - the texture is drawn onto the background directly
// OneOne alpha blending is enabled, texture is added onto the background.
// AlphaInvAlpha means the alpha value*the vertex alpha does a blend between texture and background
// OneInvAlpha means the 1-alpha value*the vertex alpha effects how solid the background appears
//
enum gos_AlphaMode
{
	gos_Alpha_OneZero=1,			// Solid, no blending, 100% supported
	gos_Alpha_OneOne,				// Used for saturation effects
	gos_Alpha_AlphaInvAlpha,		// Most common blending mode used, 100% supported
	gos_Alpha_OneInvAlpha,			// Wide support for this mode
	gos_Alpha_AlphaOne,				// Alpha mode used in MW4
};

//
// Filter modes (Used for gos_State_Filter)
//
enum gos_FilterMode
{
	gos_FilterNone=1,			// Point sampling
	gos_FilterBiLinear,			// BiLinear filtering
	gos_FilterTriLinear			// The two closest mipmap levels are chosen and then combined using a bilinear filter
};

//
// Texture addressing mode (Used for gos_State_TextureAddress)
//
enum gos_TextureAddressMode
{
	gos_TextureWrap=1,			// Wrap textures u,v's
	gos_TextureClamp,			// Clamp u,v values to 0.0 and 1.0
};

//
// Texture shading mode (Used for gos_State_ShadeMode)
//
enum gos_ShadeAddressMode
{
	gos_ShadeFlat=1,			// The 1st vertices argb values use for all three vertices
	gos_ShadeGouraud,			// All vertex argb colors are iterated across the triangle
};

//
// Texture blending mode (Used for gos_State_TextureMapBlend)
//
enum gos_TextureMapBlendMode
{
	gos_BlendDecal=1,				// The vertex colors are ignored, the alpha and RGB are copied from the texture
	gos_BlendModulate,				// When using an ALPHA or KEYED texture, the alpha comes from the texture. When a SOLID texture, the alpha comes from the vertices.
	gos_BlendModulateAlpha,			// The alpha at the vertices is multiplied with the alpha in the texture. When a SOLID texture, the alpha comes from the vertices.
};

//
// Culling modes (Used for gos_State_Culling)
//
enum gos_CullMode
{
	gos_Cull_None=1,			// None - all triangles rendered
	gos_Cull_CW,				// Clockwise polys not drawn
	gos_Cull_CCW				// CounterClockWise polys not drawn
};

//
// Compare modes (Used for Stencil functions)
//
enum gos_CompareMode
{
	gos_Cmp_Never=1,			// Always fail the test
	gos_Cmp_Less=2,				// Accept when value is less than the reference
	gos_Cmp_Equal=3,			// Accept when value is equal to the reference
	gos_Cmp_LessEqual=4,		// Accept when value is less than or equal to the reference
	gos_Cmp_Greater=5,			// Accept when value is greater than the reference
	gos_Cmp_NotEqual=6,			// Accept when value is not equal to the reference
	gos_Cmp_GreaterEqual=7,		// Accept when value is greater than or equal to the reference
	gos_Cmp_Always=8,			// Always pass the test
};

//
// Functions for stencil operations
//
enum gos_StencilFunctions
{
	gos_Stencil_Keep=1,			// Do not update the stencil buffer
	gos_Stencil_Zero=2,			// Set stencil buffer to 0
	gos_Stencil_Replace=3,		// Set stencil buffer to reference value
	gos_Stencil_IncrSat=4,		// Increment and clamp at 255
	gos_Stencil_DecrSat=5,		// Decrement and clamp at 0
	gos_Stencil_Invert=6,		// Invert the stencil bits
	gos_Stencil_Incr=7,			// Increment the stencil value
	gos_Stencil_Decr=8,			// Decrement the stencil value
};

//
// Supported multitexture modes
//
enum gos_MutitextureModes
{
	gos_Multitexture_None=0,			// Multitexture is disabled
	gos_Multitexture_LightMap=1,		// The second texture will be modulate2X with the base texture
	gos_Multitexture_SpecularMap=2,		// The second texture will be ADDed with the base texture
	gos_Multitexture_DetailTexture=3,	// The second texture will be blended with the 1st based on the alpha channel in the 1st texture
	gos_Multitexture_BumpEnvMap=4,		// Tex0=base (u0,v0), Tex1=bump (u0,v0), Tex2=envmap (u1,v1)
	gos_Multitexture_BumpDotMap=5,		// Tex0=base (u0,v0), Tex1=normalmap (u0,v0)
};


//
// Renderstate offsets in structure.
//
enum gos_RenderState
{
	gos_State_Texture=1,		// Default: 0						Current texture handle. 0=No texture

	gos_State_Texture2,			// Default: 0						2nd Texture handle used in multitexture rendering modes

	gos_State_Texture3,			// Default: 0						3rd Texture handle used in bump environment map rendering mode

	gos_State_Filter,			// Default: gos_FilterNone			gos_FilterMode

	gos_State_ZCompare,			// Default: 1						0=No z buffer test, 1=LessEqual test with z buffer, 2=Less test

	gos_State_ZWrite,			// Default: 1						true/false - write to ZBuffer enabled/disabled

	gos_State_AlphaTest,		// Default: 0						true/false - Do not update screen or Z with Alpha=0 pixels

	gos_State_Perspective,		// Default: 1						true/false - Enable perspective correct rendering

	gos_State_Specular,			// Default: 0						true/false - Enable specular highlights

	gos_State_Dither,			// Default: 0						true/false	(Improves gouraud shading)

	gos_State_Clipping,			// Default: 0						1=D3D clipping, 2=Guard band clipping if available or D3D Clipping if not

	gos_State_WireframeMode,	// Default: 0						true/false - Enable wireframe mode

	gos_State_AlphaMode,		// Default: gos_Alpha_OneZero		gos_AlphaMode

	gos_State_TextureAddress,	// Default: gos_TextureWrap			gos_TextureAddressMode

	gos_State_ShadeMode,		// Default: gos_ShadeGouraud		gos_ShadeAddressMode (Note in FLAT, set all vertex colors to the same to allow clipping to work correctly)

	gos_State_TextureMapBlend,	// Default: gos_BlendModulateAlpha	gos_TextureMapBlendMode

	gos_State_MipMapBias,		// Default: 0						Number of larger mipmap levels to not use (Max value=4 - would means 256*256 textures used the 16*16)

	gos_State_Fog,				// Default: 0						Pointer to the fog color (when not 0 application must use 'f' in vertex for fog density)

	gos_State_MonoEnable,		// Default: 0						This is a hint to the software rasterizer that the RGB colors of vertices are all the same (intensity). Bit 8 enables 'pixel doubling' in Blade only.

	gos_State_Culling,			// Default: gos_CullMode			Default gos_Cull_None, This renderstate rejects polygons if they are facing away or towards the screen

	gos_State_StencilEnable,	// Default: false					true/false  - Enable stencil operations

	gos_State_StencilFunc,		// Default: gos_Cmp_Never			Set to one of the gos_CompareMode values

	gos_State_StencilRef,		// Default: 0						Set to the pixel value to compare`

	gos_State_StencilMask,		// Default: 0xffffffff				Used to mask the reference and pixel before the compare

	gos_State_StencilZFail,		// Default: gos_Stencil_Keep		Operation on the stencil buffer to perform when the function passes, but the Z buffer test fails

	gos_State_StencilFail,		// Default: gos_Stencil_Keep		Operation on the stencil buffer to perform when the function fails

	gos_State_StencilPass,		// Default: gos_Stencil_Keep		Operation on the stencil buffer to perform when the function passes and so does the Z buffer test

	gos_State_Multitexture,		// Default: gos_Multitexture_None	Select multitexture mode for rendering (see gos_GetMachineInformation to see if modes are valid)

	gos_State_Ambient,			// Default: 0xffffff				Set the Ambient lighting for the scene when using hardware T&L
	
	gos_State_Lighting,			// Default: 0						true / flase - Enables D3D lighting when using hardware T&L

	gos_State_NormalizeNormals,	// Default: 0						true / false - Enables automatic normalization of vertex normals when using hardware T&L

	gos_State_VertexBlend,		// Default: 0						Number of blend weights in each vertex to blend (Only 0 or 1 valid currently)

	gos_State_Terrain,			// Default: 0						true/false - terrain draw with tessellation shader

	gos_State_Water,			// Default: 0						true/false - water draw with animated noise

	gos_State_Overlay,			// Default: 0						true/false - overlay with GPU projection + shadow sampling

	gos_State_IsHUD,			// Default: 0						true/false - buffer draw for post-postprocess HUD replay

	gos_MaxState				// Marker for last render state
};

//
// Vertex used by low level rasterizer
//
// You should us the following equation to turn x,y coords from 0.0-1.0 into valid
// values inside the current viewport. (Use GetViewport to get these values).
// The application can work these values out itself Environment.screenWidth and Height should be used.
// Note that the screen size could change each frame, so make sure the application can deal with this.
//
// x = x*ViewportMulX + ViewportAddX
// y = y*ViewportMulY + ViewportAddY
//
struct gos_VERTEX
{
	float x,y;					// Screen coords	- must be 0.0 to Environment.screenWidth/Height (no clipping occurs unless gos_State_Clipping is true)
	float z;					// 0.0 to 0.99999	- Used for visiblity check in ZBuffer (1.0 is not valid)
	float rhw;					// 0.0 to 1.0		- reciprocal of homogeneous w - Used for perspective correct textures, fog and clipping
	DWORD argb;					// Vertex color and alpha (alpha of 255 means solid, 0=transparent)
	DWORD frgb;					// Specular color and fog
	float u,v;					// Texture coordinates

};

// Extra per-vertex terrain data for tessellation (world pos + normal)
// Stored in a separate VBO, bound alongside gos_VERTEX at draw time
struct gos_TERRAIN_EXTRA {
    float wx, wy, wz;    // world-space position (from Vertex::vx, vy, elevation)
    float nx, ny, nz;    // vertex normal (from PostcompVertex::vertexNormal)
};

//
// This vertex type is used for rendering with 2 textures at once, it is identical to the normal vertex structure, but with 2 u,v's
//
struct gos_VERTEX_2UV
{
	float x,y;					// Screen coords	- must be 0.0 to Environment.screenWidth/Height (no clipping occurs unless gos_State_Clipping is true)
	float z;					// 0.0 to 0.99999	- Used for visiblity check in ZBuffer (1.0 is not valid)
	float rhw;					// 0.0 to 1.0		- reciprocal of homogeneous w - Used for perspective correct textures, fog and clipping
	DWORD argb;					// Vertex color and alpha (alpha of 255 means solid, 0=transparent)
	DWORD frgb;					// Specular color and fog
	float u1,v1;				// Texture coordinates
	float u2,v2;				// Texture coordinates

};

//
// This vertex type is used for rendering with 3 textures at once, it is identical to the normal vertex structure, but with 3 u,v's
// Expected use:  u1,v1 = base texture  u2,v2 = bump map  u3,v3 = environment map
//
struct gos_VERTEX_3UV
{
	float x,y;					// Screen coords	- must be 0.0 to Environment.screenWidth/Height (no clipping occurs unless gos_State_Clipping is true)
	float z;					// 0.0 to 0.99999	- Used for visiblity check in ZBuffer (1.0 is not valid)
	float rhw;					// 0.0 to 1.0		- reciprocal of homogeneous w - Used for perspective correct textures, fog and clipping
	DWORD argb;					// Vertex color and alpha (alpha of 255 means solid, 0=transparent)
	DWORD frgb;					// Specular color and fog
	float u1,v1;				// Texture coordinates
	float u2,v2;				// Texture coordinates
	float u3,v3;				// Texture coordinates

};

//
// Setup a viewport, must be called before drawing
//
// Defines the region of the monitor the 3D objects will be rendered too.
// 0.0 0.0 1.0 1.0 would be whole screen with 0,0 in the top left
// 1.0 1.0 0.0 0.0 would be whole screen with 0,0 in bottom right
// -0.5 -0.5 0.5 0.5 would be whole screen with 0.0 in the middle
//
// If FillZ is true the ZBuffer will be cleared with the value Zbuffer (0.0 to 1.0)
// If FillBG is true the background will be cleared to the color BGColor
//
// Normal applications will fill the Z buffer with 1.0
//
void __stdcall gos_SetupViewport( bool FillZ, float ZBuffer, bool FillBG, DWORD BGColor, float top, float left, float bottom, float right, bool ClearStencil=0, DWORD StencilValue=0 );

//
// The values returned must be used to transform the x,y coords into the current
// viewport window. This is how the values should be used.
//
// x = x*ViewportMulX + ViewportAddX
// y = y*ViewportMulY + ViewportAddY
//
// If you call gos_SetupViewport you should call this function again. You should also
// call this function at least once per frame as when the window size changes, these
// values may change.
//
void __stdcall gos_GetViewport( float* pViewportMulX, float* pViewportMulY, float* pViewportAddX, float* pViewportAddY );

// [FORCE-43 v1] Single source of truth for the centered 4:3 pillarbox rect.
// Given a target surface of (w x h) pixels, writes the centered 4:3 sub-rect
// (ox,oy,obw,obh) and returns true when boxing is active. Default ON; disable
// with MC2_FORCE_43=0 (then returns false and the rect is the full surface).
// Used by the final composite (scene letterbox), the mouse normalize/warp
// (box-relative remap so pick stays aligned), and any HUD viewport so the whole
// frame pillarboxes coherently. On a 4:3 surface returns the full rect (no-op).
bool __stdcall gos_Compute43Box( int w, int h, int* ox, int* oy, int* obw, int* obh );

//
// Draw points, pass a pointer to an array of gos_VERTEX's - every vertex is a new point
//  (you must set the texture to 0 if you want to disable texture mapping on the points)
//
void __stdcall gos_DrawPoints( gos_VERTEX* Vertices, int NumVertices );

//
// Draw lines, pass a pointer to an array of gos_VERTEX's - every two vertices is a new line
//  (you must set the texture to 0 if you want to disable texture mapping on the points)
//
void __stdcall gos_DrawLines( gos_VERTEX* Vertices, int NumVertices );

//
// Draw triangles, pass a pointer to an array of gos_VERTEX's - every three vertices is a new triangle
//
void __stdcall gos_DrawTriangles( gos_VERTEX* Vertices, int NumVertices );



//
// Draw quads, pass a pointer to an array of gos_VERTEX's - every four vertices is a new quad
//
void __stdcall gos_DrawQuads( gos_VERTEX* Vertices, int NumVertices );

//
// This API allows you to pass an array of indices and an array of vertices to be rendered.
//
// The x,y positions must be already transformed into the viewport using the constants returned
// by gos_GetViewport.
//
// The vertex colors in the array may be changed in some wireframe modes. Otherwise the data is
// not altered.
//
void __stdcall gos_RenderIndexedArray( gos_VERTEX* pVertexArray, DWORD NumberVertices, WORD* lpwIndices, DWORD NumberIndices );
void __stdcall gos_RenderIndexedArray( gos_VERTEX_2UV* pVertexArray, DWORD NumberVertices, WORD* lpwIndices, DWORD NumberIndices );
void __stdcall gos_RenderIndexedArray( gos_VERTEX_3UV* pVertexArray, DWORD NumberVertices, WORD* lpwIndices, DWORD NumberIndices );

void __stdcall gos_InvalidateRenderStateCache();

// Terrain tessellation API
void __stdcall gos_SetTerrainTessParams(float level, float near_dist, float far_dist);
void __stdcall gos_SetTerrainPhongAlpha(float a);
void __stdcall gos_SetTerrainDisplaceScale(float s);
void __stdcall gos_SetTerrainWireframe(bool w);
void __stdcall gos_SetTerrainDebugMode(float mode);
float __stdcall gos_GetTerrainDebugMode();
bool __stdcall gos_IsTerrainTessellationActive();
// ISSUE-34: modern shadow/render path (shadow_terrain material loaded).
// Shadow builds + blob-shadow suppression + GPU transform skips key on this,
// NOT on tessellation — near-plane behavior stays uniform when tess is off.
bool __stdcall gos_IsModernShadowPathActive();

// Shadow coordinate API (raw MC2 coordinates for shadow matrix)
void gos_GetTerrainLightDir(float* x, float* y, float* z);

// VK-TERRAIN-LODFADE: camera position (Stuff/MLR space) for the terrain island's
// camera-distance LOD fade port. Mirrors gos_GetTerrainLightDir's free-function shape.
void gos_GetTerrainCameraPos(float* x, float* y, float* z);

// SCENE-LIGHTING-STATE-1: read-only current sky number (-1 = none/unset).
int gos_GetSkyNumber();

// Mission surface bounds and the shared shadow sun clamp.
void gos_SetMapHalfExtent(float halfExtent);
void gos_SetWaterElevation(float elevation);
// 1091: [Water] OpenSea of the map's .fit. -1 = the rule (RenderCore/open_water.h: open sea where a body covers 75 % of a map side), 0 = all
// water is still, 1 = all of it is open sea. The terrain height snapshot builds the surf field from it.
void gos_SetWaterOpenSea(int openSea);
int gos_GetWaterOpenSea();
// Counts gos_SetWaterOpenSea calls (one per map load or new editor map): every map load logs its water bodies, even the same map again.
unsigned gos_GetWaterOpenSeaLoads();
// 1093: [Water] RiverReverse of the map's .fit. 1 turns every river with no lake or sea at one end the other way round (RenderCore/river_flow.h); 0 = the rule.
void gos_SetWaterRiverReverse(int reverse);
int gos_GetWaterRiverReverse();
int mc2WaterBiasLegacy();
float mc2ShadowMinSunAltDeg();
// MC2_SHADER_PATH_TINT: debug-only. 1 = each candidate ground shader outputs a
// unique solid color so the render path of a given surface can be identified
// visually. Default 0 => byte-identical normal rendering. See gos_postprocess.cpp.
int   mc2ShaderPathTint();
// F1 unified-projection API: the engine matrices are glm::mat4 (row-vector convention, mclib/math/mc2_xform.h).
#include "../../../mclib/math/glm_config.h"
// F1 Stage A unified-projection production setter. Repackages column-major
// Stuff::Matrix4D -> row-major and writes the terrain_mvp_ cache so all
// gos_GetTerrainMVPMat4() callers inherit transparently.
void __stdcall gos_SetWorldToClipGL(const glm::mat4& mat);
void __stdcall gos_SetTerrainCameraPos(float x, float y, float z);

// World-space overlay batch API ─────────────────────────────────────────────
// Accumulate world-space quads during land->render() and the decal producers.
// gos_DrawTerrainOverlays / gos_DrawDecals are called from txmmgr::renderLists()
// at the correct phase (after terrain DRAWALPHA detail, before 3D objects).
//
// WorldOverlayVert layout (28 bytes):
//   wx,wy,wz  — MC2 world space: x=east, y=north, z=elev
//   u,v       — texture coordinates
//   fog       — fog factor [0,1]: 1=clear (nearby), 0=fully fogged
//   argb      — BGRA packed byte color (same as gos_VERTEX.argb)
struct WorldOverlayVert {
    float wx, wy, wz;
    float u, v;
    float fog;
    unsigned int argb;
};

// Push one triangle (3 verts) to the terrain overlay batch.
// Used for alpha cement perimeter/transition tiles.  texHandle = cement texture atlas.
void __stdcall gos_PushTerrainOverlay(const WorldOverlayVert* verts3, unsigned int texHandle);

// Push one triangle (3 verts) to the decal batch.
// Used for ground decals.  texHandle identifies the decal atlas.
void __stdcall gos_PushDecal(const WorldOverlayVert* verts3, unsigned int texHandle);

// Flush batches to GPU — call from renderLists() after terrain DRAWALPHA detail.
// Each function clears its batch vector after drawing (ready for next frame).
void __stdcall gos_DrawTerrainOverlays();
void __stdcall gos_DrawDecals();
// ─────────────────────────────────────────────────────────────────────────────

// Terrain splatting API (material textures, lighting)
void gos_SetTerrainLightDir(float x, float y, float z);
// Fog of war darkening: circles (x, y, radius; world units, up to 64) of home-team visual range, count < 0 = off;
// strengthScale multiplies the tuned strength (Overview fades it). Strength itself is visual_tuning fogOfWarStrength.
void gos_SetFogOfWarCircles(std::span<const float> xyr, bool on, float strengthScale);
extern "C" void gos_SetFogOfWarStrength(float strength);
// CEMENT-NIGHT-LIGHT-1: mission flat-pad light colour (0..1), the legacy
// per-vertex value burnInShadows bakes into the colormap; cement/overlay
// shaders multiply it into their RAW (unburned) texels. Killswitch
// MC2_CEMENT_MISSION_LIGHT=0 forces (1,1,1) inside the setter.
void gos_SetTerrainMissionFlatLight(float r, float g, float b);
void gos_SetTerrainDetailParams(float tiling, float strength);
// Detail-normal slot `index` (0-8) takes a texture from gos_NewTerrainNormalTexture and owns it from then on.
void gos_SetTerrainMaterialNormal(int index, DWORD handle);
void gos_SetTerrainCellBombParams(float scale, float jitter, float rotation);
void gos_SetTerrainPOMParams(float scale, float minLayers, float maxLayers);
// A width x width RGBA8 detail-normal texture as a gos texture handle (REPEAT, linear, no mips); its texels stay with the handle
// while the Vulkan umbrella is armed, for the Vulkan terrain island. INVALID_TEXTURE_ID on failure.
DWORD gos_NewTerrainNormalTexture(const unsigned char* rgbaData, int width);

// CPU displacement query API
float gos_GetTerrainPhongAlpha();
float gos_GetTerrainDisplaceScale();
float gos_GetTerrainDetailTiling();

// Shadow softness (penumbra radius in texels for Poisson disk sampling)
void gos_SetTerrainShadowSoftness(float s);
float gos_GetTerrainShadowSoftness();

// Terrain draw killswitch
void gos_SetTerrainDrawEnabled(bool e);
bool gos_GetTerrainDrawEnabled();

// HUD scale factor. 1.0 = unchanged. < 1.0 shrinks in-game HUD.
// Scale is applied in flushHUDBatch() only when gos_SetHudScaleActive(true)
// has been called (i.e. mission is running). Menus/logistics are untouched.
// Mouse-input hit-testing is inverse-transformed via gos_HudInverseMousePoint().
void  gos_SetHudScale(float s);
float gos_GetHudScale();
float gos_GetHudScaleEffective();   // dev scale x player UiScale, held to the visible screen width
int   gos_GetUiScaleStepPercent(int option);   // the percent an option step draws at on this screen (100 = shipped look)
void  gos_HudForwardFraction(float& x, float& y);   // authored HUD point to its drawn place, as fractions of the drawable
void  gos_SetHudScaleActive(bool on);
bool  gos_GetHudScaleActive();

// HUD-scale exemption. While set true, HUD draw calls recorded are NOT shrunk by
// the bottom-band s_hud_scale transform. Bracket around the mouse cursor sprite
// and modal dialogs (quit prompt etc.) so the HUD-fit shrink only moves in-game
// HUD chrome -- never the pointer or a popup (which otherwise jump/tear at the
// 60%-height gate). Set true before the draw, false after.
void  gos_SetHudScaleExempt(bool on);
bool  gos_GetHudScaleExempt();
// True while world effects are recorded into the HUD tail; the cockpit interior is drawn over those, not under them.
void  gos_SetHudWorldFx(bool on);

// Transform a complete display-only HUD panel (text and chrome) before the
// canvas remap. End also exempts these draws from the bottom-band shrink.
size_t gos_BeginHudPanel();
void gos_EndHudPanel(size_t firstDraw, float scale);

// Inverse of the 9-slice HUD transform. Given a screen-pixel point the user
// clicked on, returns the "authored" pixel coord where the game logic placed
// the HUD element. No-op when scale == 1.0. Safe to call every frame.
void  gos_HudInverseMousePoint(float& x, float& y);
// The canvas part of the above alone, for chrome drawn canvas-remapped but not band-scaled (the pause panel).
void  gos_HudCanvasInversePoint(float& x, float& y);

// UI-ASPECT-ANCHOR-1: 16:9 UI canvas. Front-end screens (MainMenu /
// MissionBegin render) assert per frame; auto-latched at flushHUDBatch.
// gos_ComputeUiCanvasBox mirrors gos_Compute43Box: fills the centered 16:9
// canvas rect within a w x h surface, returns true only when active AND the
// canvas differs from the full surface. Killswitch MC2_UI_ASPECT_ANCHOR=0.
void __stdcall gos_SetUiCanvasActive(bool on);
bool gos_IsUiCanvasActive();
// Edge-scroll: size of each window edge strip the OS cursor cannot reach because the window hangs off its display
// (windowed 4096x2160 on a narrower monitor), as a fraction of the window width (left/right) or height (top/bottom);
// callers scale by the logical screenWidth/Height. Zero when fully on-screen.
void gos_GetEdgePanInsets(float* left, float* right, float* top, float* bottom);
// The part of the window the player can see (window clipped to its display), as window fractions; 0,0,1,1 when it
// fits. Cached; the SDL event loop calls gos_InvalidateVisibleRect on move/resize/display change.
void gos_GetVisibleRectFractions(float* left, float* top, float* right, float* bottom);
void gos_InvalidateVisibleRect();
// Post-canvas offset (full-surface fractions) added to HUD draws recorded while set; the video panel uses it to sit in
// the corner of the visible area. Reset to 0,0 after the draws.
void __stdcall gos_SetHudPostOffset(float fx, float fy);
bool __stdcall gos_ComputeUiCanvasBox(int w, int h, int* ox, int* oy, int* obw, int* obh);

// UI-ASPECT-ANCHOR-1, in-mission HUD variant. mission.cpp asserts
// gos_SetHudCanvasActive(true/false) alongside gos_SetHudScaleActive at
// mission start/end. While active, flushHUDBatch remaps all NON-scaleExempt
// HUD draw calls into the centered 16:9 canvas (wider displays show extra
// terrain in the flanks); the cursor sprite + modal dialogs (scaleExempt)
// and the world-pick mouse stay full-surface. Hit-tests for remapped HUD
// chrome must use userInput->getMouseHudX/Y (gos_HudInverseMousePoint
// inverts canvas + shrink), NOT raw getMouseX/Y.
//
// NOTE for the ImGui HUD port: when converting an in-mission HUD panel to
// ImGui, query gos_ComputeHudCanvasBox(Environment.drawableWidth,
// Environment.drawableHeight, ...) and lay the panel out inside that box in
// display pixels (scale authored 800x600 coords by bw/800, bh/600 and add
// bx, by) -- that is the exact rect the legacy HUD chrome is remapped into,
// so mixed legacy+ImGui HUD stays aligned during the migration. Front-end
// (menu) pages instead assert gos_SetUiCanvasActive and get this for free
// via UiDefs PageScale.
void __stdcall gos_SetHudCanvasActive(bool on);
// Per-call canvas exemption bracket: -1 (default) = follow the shrink-exempt
// bracket (cursor / modal dialogs / world-anchored overlays stay full-surface);
// 0 = force canvas remap (force-group bar: shrink-exempt but hits via
// getMouseHudX); 1 = force mission-canvas exemption. Full-drawable quads
// skip both mission and front-end canvases. Save/restore around draws.
constexpr int gos_HudQuadFullDrawable = 2;
void __stdcall gos_SetHudCanvasExemptMode(int mode);
int  __stdcall gos_GetHudCanvasExemptMode();
// Arms the next HUD quad as the span of a segmented bar: the flush lays count segments of one integer pixel width and gap
// across it in device pixels. variant: 1 plain, 2 dark backing, 3 taller with backing.
void __stdcall gos_SetHudSegmentBar(int count, int lit, unsigned litColor, unsigned emptyColor, unsigned backColor, int variant);
// Also arms the roster strip on that quad (call after gos_SetHudSegmentBar): the quad spans [card inner left, right] x [name bar
// bottom, portrait frame top]; the f* values are fractions of it. The flush draws the mech bar and the pips on one device-pixel row.
void __stdcall gos_SetHudRosterStrip(int group, float fMechL, float fDiv, float fPortR, float fBlueTop, float mechFill, unsigned mechColor, unsigned mechEmpty, int forcedGap);
// Tags the next HUD text draw: the flush centres its ink vertically in the blue name bar of the strip with the same group.
void __stdcall gos_SetHudTextGroup(int group);
bool __stdcall gos_ComputeHudCanvasBox(int w, int h, int* ox, int* oy, int* obw, int* obh);


// GPU particle bridge — narrow GL-name resolver.
// Returns the raw OpenGL texture name (GLuint) for a resident GOS texture
// handle.  Returns 0 if the handle is 0, out-of-bounds, or the slot is null
// (texture evicted or not yet uploaded).  Read-only: no ref-count side
// effects, no eviction, no async work.

//
// Set a renderstate
//
// All renderstates have defaults, they stay set over multiple frames until changed.
//
void __stdcall gos_SetRenderState( gos_RenderState RenderState, int Value );


//
// Save and restore all the current renderstate settings. These are saved on a linked list, so can be nested. If they are not all pop'ed by the end of update renderers, an error will be generated
//
void __stdcall gos_PushRenderStates();
void __stdcall gos_PopRenderStates();














//
// Vertex definition for transform and lighting (Identical to D3DVERTEX)
//
struct gosD3DVERTEX
{
	float x,y,z;
	float nx,ny,nz;
	float u,v;

};

//
// Vertex definition for transform and lighting with two u,v coordinates
//
struct gosD3DVERTEX_2UV
{
	float x,y,z;
	float nx,ny,nz;
	float u1,v1, u2,v2;

};

//
// Vertex definition for transform with no lighting
//
struct gosD3DLVERTEX
{
	float x,y,z;
	DWORD unused;			// This DWORD is unused and is here to match the D3DLVETEX type
	DWORD argb;
	DWORD frgb;
	float u,v;

};

//
// Vertex definition for transform with no lighting with two u,v coordinates
//
struct gosD3DLVERTEX_2UV
{
	float x,y,z;
	DWORD argb;
	DWORD frgb;
	float u1,v1, u2,v2;

};

//
// Vertex definition for transform, blending and lighting with two u,v coordinates
//
struct gosD3DBLENDVERTEX
{
	float x,y,z;
	float blend;
	float nx,ny,nz;
	float u,v;

};

//
// Vertex definition for transform, blending and lighting with two u,v coordinates
//
struct gosD3DBLENDVERTEX_2UV
{
	float x,y,z;
	float blend;
	float nx,ny,nz;
	float u1,v1, u2,v2;

};




//
// Used to specify type of vertex when creating vertex buffer or rendering an array of vertices
//
enum gosVERTEXTYPE
{
	VERTEX_gos_VERTEX=1,				// Old style untransformed and unlit vertex
	VERTEX_gos_VERTEX_2UV,				// Old style untransformed and unlit vertex with TWO u,v coords
	VERTEX_gosD3DLVERTEX,				// D3D transforms and clips by does not light
	VERTEX_gosD3DLVERTEX_2UV,			// D3D transforms and clips by does not light with TWO u,v coords
	VERTEX_gosD3DVERTEX,				// D3D transforms, clips and lights
	VERTEX_gosD3DVERTEX_2UV,			// D3D transforms, clips and lights with TWO u,v coords
	VERTEX_gosD3DBLENDVERTEX,			// D3D transforms, clips, blends and lights
	VERTEX_gosD3DBLENDVERTEX_2UV,		// D3D transforms, clips, blends and lights with TWO u,v coords
	VERTEX_gos_VERTEX_3UV,				// Old style untransformed and unlit vertex with TWO u,v coords

};


//
// Vector definition (Identical to D3DVECTOR)
//
using gosVECTOR = vec3;


//
// Matrix definition (Identical to D3DMATRIX)
//
using gosMATRIX = mat4;


//
// Color definition (Identical to D3DCOLORVALUE)
//
struct gosCOLOR
{
	float r,g,b,a;

};


//
// Material definition (Identical to D3DMATERIAL7)
//
struct gosMATERIAL
{
	gosCOLOR	diffuse;
	gosCOLOR	ambient;
	gosCOLOR	specular;
	gosCOLOR	emissive;
	float		power;

};


//
// Used to specify type of light (Identical to D3DLIGHTTYPE)
//
enum gosLIGHTTYPE
{
	LIGHT_POINT=1,
	LIGHT_SPOT,
	LIGHT_DIRECTIONAL,

};


//
// Light definition (Identical to D3DLIGHT7)
//
struct gosLIGHT
{
    gosLIGHTTYPE	dltType;
    gosCOLOR		dcvDiffuse;
    gosCOLOR		dcvSpecular;
    gosCOLOR		dcvAmbient;
    gosVECTOR		dvPosition;
    gosVECTOR		dvDirection;
    float			dvRange;
    float			dvFalloff;
    float			dvAttenuation0;
    float			dvAttenuation1;
    float			dvAttenuation2;
    float			dvTheta;
    float			dvPhi;

};


//
// Used to specify which matrix (Identical to D3DTRANSFORMSTATETYPE)
//
enum gosTRANSFORMTYPE
{
	MATRIX_WORLD=1,
	MATRIX_VIEW,
	MATRIX_PROJECTION,
	MATRIX_WORLD1,				// 2nd world matrix used in vertex blending

};


//
// Used to specify type of primitive being rendered in gos_RenderIndexedArray and gos_RenderVertexBuffer
//
enum gosPRIMITIVETYPE
{
	PRIMITIVE_POINTLIST=1,
	PRIMITIVE_LINELIST=2,
	PRIMITIVE_TRIANGLELIST=3,

};









//
// Transforms and renders an indexed array of vertices
//
// NOTE: When PrimitiveType is a POINTLIST the lpwIndices and NumberIndices are ignored, it is treated as a list of points
//
void __stdcall gos_RenderIndexedArray( void* pVertexArray, DWORD NumberVertices, WORD* lpwIndices, DWORD NumberIndices, gosVERTEXTYPE VertexType, gosPRIMITIVETYPE PrimitiveType=PRIMITIVE_TRIANGLELIST );

// Bind shadow map textures + uniforms to an already-applied material (for GPU-projected objects)
void __stdcall gos_SetupObjectShadows(HGOSRENDERMATERIAL material);












//
// This call is only valid during GameLogic (not inside update renderers).
//
// Applications should not assume the mode has changed, because the user could always override it, enter a window mode, an error caused software rendering etc...
//
// Applications should always use the current Environment variable for screen width and height. These are valid and will not change during UpdateRenderers.
//
// Applications can use gos_GetMachineInformation to query for device information.
//
// bitDepth can be 16 or 32 only
// Device can be 0 to gos_GetMachineInformation(gos_Info_NumberDevices)-1
//
// disableZBuffer, AntiAlias and RenderToVram can be used during different sections of the game, for example the interface to speed up rendering.
//
// GotoFullScreen if true will force the Game into full screen mode. If false it will stay in the mode it is already in (window/full screen).
//
// DirtyRectangle is Bit 0=Enabled, Bit 1=Save Z buffer rectangles too, Bit 2=Save directly in system memory (don't try video memory).
//
// GotoWindowMode if true will force the game into a window mode. If false it will stay in the mode it is already in. (Not valid when GotoFullScreen is also true)
//
// EnableStencil if true will try to enable an 8 bit stencil buffer. Use gos_GetMachineInformation(gos_Info_HasStencil) to see if you have a stencil buffer available
//
// Renderer is 0 for hardware or 3 for Blade
//
void __stdcall gos_SetScreenMode( DWORD Width, DWORD Height, DWORD bitDepth=16, DWORD Device=0, bool disableZBuffer=0, bool AntiAlias=0, bool RenderToVram=0, bool GotoFullScreen=0, int DirtyRectangle=0, bool GotoWindowMode=0, bool EnableStencil=0, DWORD Renderer=0 );

// [HUD-RES-CLAMP v1] runtime gate for the 800x600 HUD render-base clamp inside
// gos_SetScreenMode. Default ON (game: legacy 2D HUD authored at 800x600, then
// upscaled). The Mission Editor calls this with false at startup so it renders
// at native window resolution and its object pick / drag-move projection stays
// aligned with the MFC window/mouse space. Runtime (not #ifdef MC2_IS_EDITOR)
// because gameos_graphics.cpp compiles into the gameos_editor lib without it.
void __stdcall gos_SetHudResClampEnabled( bool enabled );
// PERF-09 s4: options-screen resolution apply; resizes the physical window/swapchain live (the clamp still pins the logical HUD canvas).
void __stdcall gos_ApplyOptionsResolution( DWORD Width, DWORD Height );
// FULLSCREEN-RES: the saved resolution; every fullscreen entry (boot, toggle, deferred) applies it as the exclusive display mode.
void __stdcall gos_SetSavedResolution( DWORD Width, DWORD Height );
// A refused mode change reports (refused w, refused h, drawable w, drawable h actually in effect) on the window thread so the caller can
// restore its saved setting.
void __stdcall gos_SetModeFailureHook( void (*hook)(unsigned, unsigned, unsigned, unsigned) );



// PREVIEW-FBO-FIXED-800x600-1: offscreen mech-preview render target, fixed at
// 800x600 (the legacy 2D UI's native virtual canvas -- Environment.screenWidth
// stays 800x600 by design, see gos_SetHudResClampEnabled above). Bind/unbind
// around the legacy CPU MLR preview draw (SimpleCamera::render()) so it keeps
// using its existing 800x600-relative math completely unchanged; the caller
// then draws gos_GetCameraPreviewTexture() as a normal ImGui image (via
// GuiRuntime::DrawUiImage), UV-cropped to just the small preview rect and
// scaled to fit the real-resolution defs UI panel. No resolution/scale math
// needed at the call site -- ImGui's own image draw handles that.
void __stdcall gos_BeginCameraPreviewRender();
void __stdcall gos_EndCameraPreviewRender();



//
// When this is executed the WHOLE back buffer will be saved to the copy surface
//  (if you requested the Z buffer to be saved, it will also be copied).
//  You should call this when you have drawn the initial background scene.
//
void __stdcall gosDirtyRectangleSaveTarget();

//
// Specifies a region that has been rendered to on the back buffer.
//  Before the next BeginScene, GameOS will copy all these regions specified in the previous
//  frame from the copy buffer to the back buffer. In this way the whole scene does not have
//  to be re-rendered, only the areas that actually are animating or moving. If you open the
//  debugger (Control Break) or use frame graphs the whole screen will be invalidated and it
//  will be completly restored from the copy of the back buffer. This may be slower if the
//  copy is in system memory, but at least all the debugger functions should still operate as normal.
//
void __stdcall gosDirtyRectangeRestoreArea( DWORD Left, DWORD Top, DWORD Right, DWORD Bottom );

//
// The application should call this API at the start of UpdateRenderers.
//  If this returns TRUE it should re-render the whole scene and save the back buffer again.
//  This will happen if the saved surfaces were in video memory and the mode has been changed.
//  If it returns false the application can assume all the dirty rectangles have been copied over
//  and it is free to continue rendering. On some hardware, where it is not possible to save/restore
//  the back buffer this may return true every frame.
//
bool __stdcall gosDirtyRectangeLostTarget();







#pragma pack(pop)
