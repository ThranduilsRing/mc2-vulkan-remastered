#include "render_view.h"
#include "tacmap_footprint.h"
#include "radar_filter.h"
#include "iff_palette.h"
#include "alert_pings.h"
#include "pilot_targeting.h"
#include <algorithm>
#include <ranges>
#include "Gates/preferences_legacy.h"
#include "../GameOS/gameos/ui_texture.h"
#include "../mclib/texture_assets.h"
/*************************************************************************************************\
gameTacMap.cpp			: Implementation of the gameTacMap component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"gametacmap.h"
#include"team.h"
#include"comndr.h"
#include"objmgr.h"
#include"cellip.h"
#include"gamecam.h"
#include"objective.h"
#include"mission.h"
#include "../res/strings.res.h"

// ---- IN-MISSION-HUD-IMGUI-SCOPE-1 slice E (MC2_HUD_IMGUI_TACMAP, default OFF) ----
// PLAN (recon of this file):
//  * Map texture: gos handle from gos_NewTextureFromMemory (init()); bridged to
//    ImGui via HudImGui::gosTextureGLName. Same UV window as the legacy corners
//    (u,v 2/bmpWidth .. 128/bmpWidth|Height — v0 uses bmpWidth in legacy, kept).
//  * Panel rect: authored HUD rect (left/top/right/bottom from rectInfos[0] via
//    setPos) through hudShrinkPoint (bottom band — see the update() hazard
//    comment below re getMouseHudX/Y) then beginPanel (canvas remap).
//  * Overlays reuse the SAME transforms: worldToTacMap for blips/rings/markers
//    (HUD-space out), then a pure fractional hud->panel map (no re-derived
//    world math). Blip/sensor color+visibility logic factored VERBATIM into
//    collectBlips(), shared by legacy render() and the ImGui path.
//  * Objective markers: parity with RenderMarkers (non-NAV = shadowed white
//    m_markerText at worldToTacMap pos; NAV draws nothing on the tac map),
//    including the flash windowing driven by animate().
//  * Viewport footprint uses the camera frustum and stock viewingrect art.
//  * Interactions: ImGui-native (InvisibleButton over the panel). Click maps
//    panel-fraction -> authored rect -> tacMapToWorld (the exact inverse the
//    legacy update() does through getMouseHudX/Y), then dispatches the SAME
//    calls: airstrike doMove / eye->setPosition + setTarget(0) / right-click
//    doMove under useLeftRightMouseProfile. Left-drag pans continuously.
//    update() early-outs when the gate is on so clicks aren't double-handled.
#include"hudimguipanel.h"
#include "imgui.h"
#include <stdint.h>   // intptr_t (ImTextureID cast)
#include "Gates/gate.h"
#include "Gates/render_options.h"   // ACCESS-02: IffPalette, IffShapes
extern unsigned char godMode;

constexpr int SQUARE_BLIP = 0;
constexpr int DOT_BLIP = 1;
constexpr int TRIANGLE_BLIP = 2;

const float GameTacMap::s_blinkLength = .5f;
float		GameTacMap::s_lastBlinkTime = 0.f;

extern bool ShowMovers;

GameTacMap::GameTacMap()
{
	top = 0;
	left = 0;
	right = 0;
	bottom = 0;

	buildingPoints = nullptr;
	buildingCount = 0;

	navMarkerCount = 0;
	curNavMarker = -1;

	objectiveAnimationId = -1;
	objectiveFlashTime = 0.0f;
	objectiveNumFlashes = 0;
}

void GameTacMap::init( unsigned char* bitmapData, int dataSize )
{

	EllipseElement::init();
	if ( !bitmapData || dataSize < static_cast<int>( sizeof( TGAFileHeader ) ) )
	{
		bmpWidth = bmpHeight = 0;
		textureHandle = viewRectHandle = blipHandle = 0;
		return;
	}
	TGAFileHeader* pHeader = reinterpret_cast<TGAFileHeader*>(bitmapData);

	bmpWidth = pHeader->width;
	bmpHeight = pHeader->height;

	textureHandle = gos_NewTextureFromMemory(gos_Texture_Solid,".tga",bitmapData,dataSize,0);
	char path[256];
	strcpy(  path, artPath );
	strcat( path, "viewingrect.tga" );
	viewRectHandle = mc2::textures::load(path, gos_Texture_Alpha, 0 );

	strcpy( path, artPath );
	strcat( path, "blip.tga" );
	blipHandle = mc2::textures::load( path, gos_Texture_Alpha, 0 );
}

bool GameTacMap::usingImGui() const
{
	return false && !HudImGui::pinnedToLegacy();
}

void GameTacMap::update( bool rawMouse )
{
	// slice E: ImGui panel owns hover/click (ImGui-native hit-testing inside
	// renderImGui) — skip the legacy HUD-space mouse path entirely.
	if ( usingImGui() )
		return;

	Stuff::Vector2DOf<long> screen;
	// The tac map is drawn through the bottom-band HUD batch and is shrunk by
	// s_hud_scale (flushHUDBatch, single bottom-center anchor) during a mission,
	// exactly like the command bar and force-group bar. Its hit-rect
	// (left/top/right/bottom, from rectInfos[0].rect) and the tacMapToWorld
	// size math are authored at 100% coords, so the click must be mapped back
	// through the HUD-shrink inverse -- mirror the force-group bar
	// (forcegroupbar.cpp) which uses getMouseHudX/Y. Using raw getMouseX/Y here
	// made the authored rect bleed upward over the bottom-left buttons (click =
	// camera jump to top of map) and offset/mis-scaled genuine minimap clicks.
	screen.x = rawMouse ? userInput->getMouseX() : userInput->getMouseHudX();
	screen.y = rawMouse ? userInput->getMouseY() : userInput->getMouseHudY();

	float width = right - left;
	float height = bottom - top;


	if ( !inRegion(screen.x, screen.y) )
		return;

	ControlGui::instance->setRolloverHelpText( IDS_TACMAP_HELP );
	
	if ( userInput->isLeftClick() )	
	{
		screen.x -= left;
		screen.y -= top;
		
		glm::vec3 world;

		tacMapToWorld( screen, width, height, world );
		if (MissionInterfaceManager::instance()->getControlGui()->isAddingAirstrike() &&  
			MissionInterfaceManager::instance()->getControlGui()->isButtonPressed( ControlGui::SENSOR_PROBE ))
			MissionInterfaceManager::instance()->doMove(world);
		else
		{
			eye->setPosition( world, false );
			(static_cast<GameCamera*>((eye)))->setTarget( nullptr );
		}
	}
	else if ( userInput->isRightClick() && useLeftRightMouseProfile )
	{
		screen.x -= left;
		screen.y -= top;
		
		glm::vec3 world;

		tacMapToWorld( screen, width, height, world );

		MissionInterfaceManager::instance()->doMove(world);
	}

}

bool GameTacMap::animate (long objectiveId, long nFlashes)
{
	if (objectiveAnimationId == -1)
	{
		objectiveAnimationId = objectiveId - 1;
		objectiveFlashTime = 0.0f;
		objectiveNumFlashes = nFlashes;

		return true;
	}

	return false;
}

void GameTacMap::render()
{
	if (mc2::render_view::clock().turn < 2)		//Terrain not setup yet.  Left,Right,Top,Bottom are poopy!
		return;

	if ( usingImGui() && renderImGui() )
	{
		// The legacy path leaves the GPU in a known-good sticky state (the
		// preserved 13-call block below); downstream renderers inherit gos
		// render state, so the ImGui path must leave the SAME state behind.
		gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_AlphaInvAlpha);
		gos_SetRenderState( gos_State_ShadeMode, gos_ShadeGouraud);
		gos_SetRenderState( gos_State_MonoEnable, 0);
		gos_SetRenderState( gos_State_Perspective, 0);
		gos_SetRenderState( gos_State_Clipping, 2);
		gos_SetRenderState( gos_State_AlphaTest, 0);
		gos_SetRenderState( gos_State_Specular, 0);
		gos_SetRenderState( gos_State_Dither, 1);
		gos_SetRenderState( gos_State_TextureMapBlend, gos_BlendModulate);
		gos_SetRenderState( gos_State_Filter, gos_FilterBiLinear);
		gos_SetRenderState( gos_State_TextureAddress, gos_TextureWrap );
		gos_SetRenderState( gos_State_ZCompare, 0);
		gos_SetRenderState( gos_State_ZWrite, 0);
		return;
	}

	gos_VERTEX corners[5];

	gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_OneZero );

	gos_SetRenderState( gos_State_Specular, false );
	gos_SetRenderState( gos_State_AlphaTest, false );
			
	gos_SetRenderState( gos_State_Filter, gos_FilterNone );
	gos_SetRenderState( gos_State_ZWrite, 0 );
	gos_SetRenderState( gos_State_ZCompare, 0 );
	gos_SetRenderState( gos_State_Texture, textureHandle );


	for ( int i = 0; i < 4; ++i )
	{
		corners[i].rhw = 1.0f;
		corners[i].argb = 0xffffffff;
		corners[i].frgb = 0;
		corners[i].z = 0.0f;
	}


	corners[0].x = corners[2].x = left;
	corners[1].x = corners[3].x = right;
	corners[3].y = corners[2].y = bottom;
	corners[0].y = corners[1].y = top;

	corners[0].u = 2.f/static_cast<float>(bmpWidth);
	corners[3].u = 128.f/static_cast<float>(bmpWidth);
	corners[2].u = 2.f/static_cast<float>(bmpWidth);
	corners[1].u = 128.f/static_cast<float>(bmpWidth);
	corners[0].v = 2.f/static_cast<float>(bmpWidth);
	corners[3].v = 128.f/static_cast<float>(bmpHeight);
	corners[2].v = 128.f/static_cast<float>(bmpHeight);
	corners[1].v = 2.f/static_cast<float>(bmpWidth);
	
	// Missing map art leaves the bitmap size at zero: skip only the background, keep the overlays.
	if (bmpWidth > 0 && bmpHeight > 0)
	{
		gos_DrawTriangles( corners, 3 );
		gos_DrawTriangles( &corners[1], 3 );
	}


	//-----------------------------------------------------------
	// Render the objective markers
	long count = 0;
	for (const auto& pObjective : mc2::render_view::hud().objectives)
	{
		//We are there.  Start flashing.
		if ((objectiveAnimationId == count) && objectiveNumFlashes)
		{
			objectiveFlashTime += frameLength;
			if ( objectiveFlashTime > .5f )
			{
				objectiveFlashTime = 0.0f;
				objectiveNumFlashes--;
			}
			else if ( objectiveFlashTime > 0.25f)
			{
				CObjective::RenderMarkers(pObjective, this, 0);
			}

			if (objectiveNumFlashes == 0)
			{
				//Flashing is done.  We now return you to your regularly scheduled program.
				objectiveAnimationId = -1;
			}
		}
		else
		{
			CObjective::RenderMarkers(pObjective, this, 0);
		}

		count++;
	}

	// Keep the stock blend/filter setup: downstream draws inherit this state.
	gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_AlphaInvAlpha);
	gos_SetRenderState( gos_State_ShadeMode, gos_ShadeGouraud);
	gos_SetRenderState( gos_State_MonoEnable, 0);
	gos_SetRenderState( gos_State_Perspective, 0);
	gos_SetRenderState( gos_State_Clipping, 2);
	gos_SetRenderState( gos_State_AlphaTest, 0);
	gos_SetRenderState( gos_State_Specular, 0);
	gos_SetRenderState( gos_State_Dither, 1);
	gos_SetRenderState( gos_State_TextureMapBlend, gos_BlendModulate);
	gos_SetRenderState( gos_State_Filter, gos_FilterBiLinear);
	gos_SetRenderState( gos_State_TextureAddress, gos_TextureWrap );
	gos_SetRenderState( gos_State_ZCompare, 0);
	gos_SetRenderState( gos_State_ZWrite, 0);

	const glm::mat4 view = eye->worldToClipGL();
	const auto footprint = mc2::tacmapFootprint(view, eye->getPosition().z,
		0.5 * land->worldUnitsMapSide);
	std::vector<glm::vec2> vertices;
	for (const auto& point : footprint) {
		glm::vec3 world(point);
		gos_VERTEX vertex = {};
		worldToTacMap(world, vertex);
		vertices.push_back({vertex.x, vertex.y});
	}
	gos_SetRenderState(gos_State_Texture, mc2::textures::sourceId(viewRectHandle));
	// One texel for the whole shape: perspective UVs stretch the stock border into bands. Nothing is drawn over the frame.
	const auto drawInFrame = [&](const std::vector<glm::vec2>& shape, float u) {
		const auto part = mc2::clipToRect(shape, {left, top}, {right, bottom});
		for (size_t i = 1; i + 1 < part.size(); ++i) {
			gos_VERTEX triangle[3] = {};
			for (int k = 0; k < 3; ++k) {
				const glm::vec2& p = part[k == 0 ? 0 : i + k - 1];
				triangle[k].x = p.x;
				triangle[k].y = p.y;
				triangle[k].u = u;
				triangle[k].v = 0.5f;
				triangle[k].rhw = 1.0f;
				triangle[k].argb = 0xffffffff;
			}
			gos_DrawTriangles(triangle, 3);
		}
	};
	drawInFrame(vertices, 0.5f);
	// Stock UV orientation: top is far. Draw each boundary once, including
	// the light map-boundary cap when the far viewport edge is above the horizon.
	for (size_t i = 0; i < vertices.size(); ++i) {
		const size_t j = (i + 1) % vertices.size();
		const glm::vec4 a = glm::vec4(glm::vec3(footprint[i]), 1.0f) * view;
		const glm::vec4 b = glm::vec4(glm::vec3(footprint[j]), 1.0f) * view;
		const glm::vec2 ca = glm::vec2(a) / a.w, cb = glm::vec2(b) / b.w;
		const bool bold = (std::abs(ca.x - cb.x) < 0.001f && std::abs(ca.x) > 0.999f)
			|| (ca.y < -0.999f && cb.y < -0.999f);
		const float dx = vertices[j].x - vertices[i].x;
		const float dy = vertices[j].y - vertices[i].y;
		const float length = std::hypot(dx, dy);
		if (length < 0.001f) continue;
		const float halfWidth = (right - left) * (bold ? 0.006f : 0.0015f);
		const glm::vec2 across(-dy * halfWidth / length, dx * halfWidth / length);
		drawInFrame({vertices[i] + across, vertices[j] + across, vertices[j] - across, vertices[i] - across},
			15.5f / 16.0f); // stock bright border, no inner shadow band
	}

	unsigned long colors[MAX_MOVERS];
	unsigned long ringColors[MAX_MOVERS];
	glm::vec3 positions[MAX_MOVERS];
	unsigned long ranges[MAX_MOVERS];
	bool		  selected[MAX_MOVERS];
	unsigned char relations[MAX_MOVERS];

	count = collectBlips( colors, ringColors, positions, ranges, selected, relations );
	const bool cues = mc2::options::current().iffShapes;

	for ( const auto i : std::views::iota( 0, count ) )	// all rings first, the blips lie on top
	{
		drawSensor( positions[i], ranges[i], ringColors[i] );
	}
	bool bSel = 0; // draw unselected first
	for ( int j = 0; j < 2; j++ )
	{
		for ( int i = 0; i < count; i++ )
		{
			if ( selected[i] == bSel )
			{
				drawBlip( positions[i], colors[i], DOT_BLIP );
				if ( cues )
					drawCue( positions[i], relations[i], colors[i] );
			}
		}
		bSel = 1;
	}

	// ACCESS-06: alert pings over the blips (AlertPings; nothing pending or live while it is off).
	for ( const auto& ping : refreshAlertPings() )
		drawPing( ping );

	for (const auto& pin : mc2::render_view::hud().fieldMarkers)
		CObjective::RenderMarkers(pin, this, false);
}

// factored VERBATIM from the legacy render() (slice E) — shared by the legacy
// draw above and the ImGui overlay path. Arrays are caller-sized MAX_MOVERS.
void GameTacMap::extractHudBlips()
{
    unsigned long colors[MAX_MOVERS], rings[MAX_MOVERS], ranges[MAX_MOVERS];
    glm::vec3 positions[MAX_MOVERS]; bool selected[MAX_MOVERS]; unsigned char relations[MAX_MOVERS];
    const int count = extractBlips(colors, rings, positions, ranges, selected, relations);
    auto& rows = mc2::render_view::stagingHud().blips;
    rows.clear();
    for (int i = 0; i < count; ++i) rows.push_back({positions[i], colors[i], rings[i], ranges[i], selected[i], relations[i]});
}

int GameTacMap::collectBlips(unsigned long* colors, unsigned long* rings, glm::vec3* positions,
    unsigned long* ranges, bool* selected, unsigned char* relations)
{
    const auto& rows = mc2::render_view::hud().blips;
    for (size_t i = 0; i < rows.size(); ++i) {
        colors[i] = rows[i].color; rings[i] = rows[i].ring; positions[i] = rows[i].position;
        ranges[i] = rows[i].range; selected[i] = rows[i].selected; relations[i] = rows[i].relation;
    }
    return static_cast<int>(rows.size());
}

int GameTacMap::extractBlips( unsigned long* colors, unsigned long* ringColors,
							  glm::vec3* positions, unsigned long* ranges,
							  bool* selected, unsigned char* relations )
{
	int count = 0;
	// ACCESS-02: IffPalette 0 (the default) is the stock colours, byte for byte (tests/unit/test_iff_palette.cpp).
	const mc2::iff::Palette palette = mc2::iff::paletteFromOption( mc2::options::current().iffPalette );

	//------------------------------------------------------------
	// draw non-movers, must do separate check for vehicles, I'm not sure they
	// have sensors
	for ( const int i : std::views::iota( 0, MAX_TEAMS ) )
	{
		TeamSensorSystem* pSys = SensorManager->getTeamSensor( i );
		
		if ( pSys )
		{
			for ( int j = 0; j < pSys->numSensors; ++j )
			{
				SensorSystem* pSensor = pSys->sensors[j];

				if ( !pSensor )
					continue;

				if ( pSensor->owner->isDestroyed() || pSensor->owner->isDisabled() || pSensor->owner->getStatus() == OBJECT_STATUS_SHUTDOWN )
					continue;

				if ( pSensor->getRange() < 1.1 || pSensor->broken)
					continue;

				if (!pSensor->owner->getTeam())
					continue;

				ObjectClass objClass = pSensor->owner->getObjectClass();

				unsigned long colorBlip = mc2::iff::blipColor(mc2::iff::Relation::Own, pSensor->owner->getSelected(), palette);
				unsigned long colorRing = mc2::iff::ringColor(mc2::iff::Relation::Own, palette);

			
				mc2::iff::Relation relation = mc2::iff::Relation::Own;
				if ( pSensor->owner->getTeam()->isNeutral( Team::home ) )
				{
					relation = mc2::iff::Relation::Neutral;
					colorBlip = mc2::iff::blipColor(mc2::iff::Relation::Neutral, pSensor->owner->getSelected(), palette);
					colorRing = mc2::iff::ringColor(mc2::iff::Relation::Neutral, palette);
				}
				else if ( pSensor->owner->getTeam()->isEnemy( Team::home ) ) // enemy
				{
					relation = mc2::iff::Relation::Enemy;
					
					{
						colorBlip = mc2::iff::blipColor(mc2::iff::Relation::Enemy, pSensor->owner->getSelected(), palette);
						colorRing = mc2::iff::ringColor(mc2::iff::Relation::Enemy, palette);
					}
				}

				if ( objClass != BATTLEMECH && objClass != GROUNDVEHICLE)
				{
					if ( objClass == ARTILLERY )
					{
						// blink
						s_lastBlinkTime += frameLength;
						if ( s_lastBlinkTime > s_blinkLength )
						{
							colorBlip = 0;
							colorRing = 0;
							s_lastBlinkTime = 0.f;
						}

					}

					if (count == MAX_MOVERS)
						return count;
					colors[count] = colorBlip;
					ringColors[count] = colorRing;
					ranges[count] = pSensor->getRange();
					selected[count] = 0;
					relations[count] = static_cast<unsigned char>( relation );
					positions[count] = pSensor->owner->getPosition();
					count++;

				}
			}
		}
	}

	unsigned long colorBlip, colorRing;
	mc2::iff::Relation relation = mc2::iff::Relation::Own;

	//-----------------------------------------------------	
	// draw the movers
	for ( long i{}; i < ObjectManager->getNumMovers(); ++i )
	{
		MoverPtr mover = ObjectManager->getMover(i);
		if (mover && mover->getExists() && !(mover->isDestroyed() || mover->isDisabled()))
		{
			// Foot infantry / powered armor: IsSensorContact=FALSE ground vehicles (nullSignature set) and ELEMENTAL class.
			if (mover->sensorHiddenByScript() || !mc2::radar::listsOnRadar(mover->getObjectClass(), mover->hasNullSignature()))
				continue;
			SensorSystem* pSensor = mover->getSensorSystem();
			float range = pSensor ? pSensor->getRange() : 0;
			if (mover->getTeamId() == Team::home->id)
			{
				if (mover->getCommanderId() == Commander::home->getId())
				{
					if (mover->isOnGUI())
					{
						relation = mc2::iff::Relation::Own;
						colorBlip = mc2::iff::blipColor(mc2::iff::Relation::Own, mover->getSelected(), palette);
						mover->getStatus() == OBJECT_STATUS_SHUTDOWN ? colorRing = 0 : colorRing =  mc2::iff::ringColor(mc2::iff::Relation::Own, palette);
					}
					else
						continue;
				}
				else
				{
					if (mover->isOnGUI() && land->IsGameSelectTerrainPosition(mover->getPosition()) && mover->pathLocks)
					{
						relation = mc2::iff::Relation::Ally;
						colorBlip = mc2::iff::blipColor(mc2::iff::Relation::Ally, mover->getSelected(), palette);
						mover->getStatus() == OBJECT_STATUS_SHUTDOWN ? colorRing = 0 : colorRing =  mc2::iff::ringColor(mc2::iff::Relation::Ally, palette);
					}
					else
						continue;
				}
			}
			else if (mover->contactView.blip && (mover->contactView.model || ((mover->getTeamId() != Team::home->id)
				&&  (mover->getStatus() != OBJECT_STATUS_SHUTDOWN) 
				&&  (!mover->hasNullSignature())
				&&	(mover->getEcmRange() <= 0.0f) ) ))	//Do not draw sensor-only ECM mechs.
			{
				//Not on our side.  Draw by contact status
				// A neutral vehicle seen as a contact keeps the neutral look, as in the sensor branch above.
				relation = (mover->getTeam() && mover->getTeam()->isNeutral(Team::home)) ? mc2::iff::Relation::Neutral : mc2::iff::Relation::Enemy;
				colorBlip = mc2::iff::blipColor(relation, mover->getSelected(), palette);
				colorRing = mc2::iff::ringColor(relation, palette);

			}
			else
				continue;

			if (count == MAX_MOVERS)
				return count;
			colors[count] = colorBlip;
			ringColors[count] = colorRing;
			ranges[count] = range;
			selected[count] = mover->getSelected();
			relations[count] = static_cast<unsigned char>( relation );
			positions[count] = mover->getPosition();
			count++;

		}
	}

	return count;
}

// ---- slice E: ImGui tac-map panel ----

// legacy ARGB (gos) -> ImGui packed color
static ImU32 argbToImU32( unsigned long argb )
{
	return IM_COL32( static_cast<int>(( ( argb >> 16 ) & 0xff )), static_cast<int>(( ( argb >> 8 ) & 0xff )),
					 static_cast<int>(( argb & 0xff )), static_cast<int>(( ( argb >> 24 ) & 0xff )) );
}

bool GameTacMap::renderImGui()
{
	// panel over the authored HUD rect, through the bottom-band shrink (the
	// tac area is drawn shrunk by s_hud_scale — see the update() hazard
	// comment) then the canvas remap inside beginPanel.
	float pl = static_cast<float>(left), pt = static_cast<float>(top);
	float pr = static_cast<float>(right), pb = static_cast<float>(bottom);
	const float cyBand = 0.5f * ( pt + pb );
	HudImGui::hudShrinkPoint( pl, pt, cyBand );
	HudImGui::hudShrinkPoint( pr, pb, cyBand );

	if ( !HudImGui::beginPanel( "##hud_tacmap", pl, pt, pr, pb ) )
		return false;

	ImDrawList* dl = ImGui::GetWindowDrawList();
	const ImVec2 p0 = ImGui::GetWindowPos();
	const ImVec2 sz = ImGui::GetWindowSize();
	const ImVec2 p1( p0.x + sz.x, p0.y + sz.y );
	const float hudW = static_cast<float>(( right - left ));
	const float hudH = static_cast<float>(( bottom - top ));
	if ( hudW <= 0.f || hudH <= 0.f )
	{
		HudImGui::endPanel();
		return false;
	}
	// authored HUD point (worldToTacMap output space) -> panel pixels.
	// Pure fractional map: the panel rect IS the authored rect after
	// shrink+canvas, so fractions are preserved exactly.
	const float kx = sz.x / hudW, ky = sz.y / hudH;
	struct HudToPanel {
		ImVec2 o; float kx, ky; float l, t;
		ImVec2 operator()( float hx, float hy ) const
		{ return ImVec2( o.x + ( hx - l ) * kx, o.y + ( hy - t ) * ky ); }
	};
	const HudToPanel toPanel = { p0, kx, ky, static_cast<float>(left), static_cast<float>(top) };

	// keep every overlay inside the map (legacy rings clip to the map rect)
	dl->PushClipRect( p0, p1, true );

	// ---- 1) map texture: same source + UV window as the legacy corner quads
	//      (v0 uses bmpWidth exactly as legacy does)
	const uint64_t mapTex=gos_GetUiTextureId(textureHandle);
	if ( mapTex )
	{
		const ImVec2 uv0( 2.f / static_cast<float>(bmpWidth), 2.f / static_cast<float>(bmpWidth) );
		const ImVec2 uv1( 128.f / static_cast<float>(bmpWidth), 128.f / static_cast<float>(bmpHeight) );
		dl->AddImage( static_cast<ImTextureID>(static_cast<intptr_t>(mapTex)), p0, p1, uv0, uv1 );
	}

	// ---- 2) objective markers: parity with the legacy loop (RenderMarkers)
	//      incl. animate() flash windowing. Non-NAV = shadowed marker text at
	//      worldToTacMap pos; NAV draws nothing on the tac map.
	long objCount = 0;
	for (const auto& o : mc2::render_view::hud().objectives)
	{
		bool draw = true;
		if ( ( objectiveAnimationId == objCount ) && objectiveNumFlashes )
		{
			objectiveFlashTime += frameLength;
			draw = false;
			if ( objectiveFlashTime > .5f )
			{
				objectiveFlashTime = 0.0f;
				objectiveNumFlashes--;
			}
			else if ( objectiveFlashTime > 0.25f )
				draw = true;
			if ( objectiveNumFlashes == 0 )
				objectiveAnimationId = -1;
		}
		if ( draw )
		{
			if ( o.visible
				 && o.marker != NAV )
			{
				glm::vec3 objectivePos;
				objectivePos.x = o.position.x;
				objectivePos.y = o.position.y;
				objectivePos.z = 0.f;
				gos_VERTEX pos;
				worldToTacMap( objectivePos, pos );
				const char* txt = o.markerText.c_str();
				const ImVec2 ts = ImGui::CalcTextSize( txt );
				ImVec2 c = toPanel( pos.x, pos.y );
				c.x -= ts.x * 0.5f; c.y -= ts.y * 0.5f;
				// drop shadow (legacy drawShadowText offset -2,2) then text
				dl->AddText( ImVec2( c.x - 2.f, c.y + 2.f ), argbToImU32( 0xff000000 ), txt );
				dl->AddText( c, argbToImU32( 0xffffffff ), txt );
			}
		}
		objCount++;
	}

	// ---- 3) sensor rings + blips from the SHARED collection (same colors,
	//      same order, unselected-then-selected passes)
	unsigned long colors[MAX_MOVERS];
	unsigned long ringColors[MAX_MOVERS];
	glm::vec3 positions[MAX_MOVERS];
	unsigned long ranges[MAX_MOVERS];
	bool		  selected[MAX_MOVERS];
	unsigned char relations[MAX_MOVERS];
	const int count = collectBlips( colors, ringColors, positions, ranges, selected, relations );
	const bool cues = mc2::options::current().iffShapes;

	for ( int i = 0; i < count; i++ )
	{
		if ( ringColors[i] == 0 )
			continue;
		float radius = static_cast<float>(ranges[i]);
		if ( radius > 1 )
			radius += land->metersPerCell * 6.f;   // same fudge as drawSensor
		radius *= hudW / ( land->metersPerCell * land->realVerticesMapSide * 3.f );
		if (TacMap::rotate45)
			radius *= 1.41421356237f;
		gos_VERTEX v;
		worldToTacMap( positions[i], v );
		dl->AddCircle( toPanel( v.x, v.y + 1.f ), radius * kx,
					   argbToImU32( ringColors[i] ), 0, 1.5f );
	}

	const unsigned long blipGos = mc2::textures::sourceId( blipHandle );
	const uint64_t blipTex=gos_GetUiTextureId(blipGos);
	bool bSel = 0;   // unselected first, selected on top (legacy order)
	for ( int j = 0; j < 2; j++ )
	{
		for ( int i = 0; i < count; i++ )
		{
			if ( selected[i] != bSel || colors[i] == 0 )
				continue;
			gos_VERTEX v;
			worldToTacMap( positions[i], v );
			// legacy blip quad: 4.1 HUD px, texture window 0..0.250001
			const ImVec2 a = toPanel( v.x - 2.f, v.y - 2.f );
			const ImVec2 b = toPanel( v.x + 2.1f, v.y + 2.1f );
			if ( blipTex )
				dl->AddImage( static_cast<ImTextureID>(static_cast<intptr_t>(blipTex)), a, b,
							  ImVec2( 0.f, 0.f ), ImVec2( .250001f, .250001f ),
							  argbToImU32( colors[i] ) );
			else
				dl->AddRectFilled( a, b, argbToImU32( colors[i] ) );
			if ( cues )
			{
				mc2::iff::Segment seg[4];
				const int n = mc2::iff::cueSegments( mc2::iff::cueFor( static_cast<mc2::iff::Relation>( relations[i] ) ), v.x + .05f, v.y + .05f, 2.05f, seg );
				for ( int s = 0; s < n; ++s )
					dl->AddLine( toPanel( seg[s].x0, seg[s].y0 ), toPanel( seg[s].x1, seg[s].y1 ), argbToImU32( colors[i] ), 1.5f );
			}
		}
		bSel = 1;
	}

	// ACCESS-06: alert pings over the blips, the same rings the legacy path draws.
	{
		const double now = gos_GetElapsedTime( 1 );
		for ( const auto& ping : refreshAlertPings() )
		{
			glm::vec3 world( ping.x, ping.y, ping.z );
			gos_VERTEX v;
			worldToTacMap( world, v );
			const double age = now - ping.born;
			const ImU32 col = IM_COL32( 255, 176, 0, static_cast<int>( 255.f * mc2::alerts::alphaAt( age ) ) );
			dl->AddCircle( toPanel( v.x, v.y ), mc2::alerts::radiusAt( age ) * kx, col, 16, 2.f );
		}
	}

	for (const auto& pin : mc2::render_view::hud().fieldMarkers) {
		gos_VERTEX v;
		auto pos = pin.position;
		worldToTacMap(pos, v);
		const ImVec2 at = toPanel(v.x, v.y);
		const char* label = pin.markerText.c_str();
		const auto size = ImGui::CalcTextSize(label);
		const ImVec2 p(at.x - size.x * 0.5f, at.y - size.y * 0.5f);
		dl->AddText(ImVec2(p.x + 1, p.y + 1), IM_COL32_BLACK, label);
		dl->AddText(p, pin.primary ? IM_COL32(255, 225, 60, 255) : IM_COL32(110, 210, 255, 255), label);
	}
	dl->PopClipRect();

	// ---- 4) interactions: ImGui-native hit-testing, same dispatch calls as
	//      the legacy update() (which early-outs while this gate is on)
	ImGui::SetCursorScreenPos( p0 );
	ImGui::InvisibleButton( "##hud_tacmap_hit", sz,
		ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight );

	if ( ImGui::IsItemHovered() && ControlGui::instance )
		ControlGui::instance->setRolloverHelpText( IDS_TACMAP_HELP );

	const bool leftGo  = ImGui::IsItemActive() && ImGui::IsMouseDown( ImGuiMouseButton_Left );
	const bool leftClick  = ImGui::IsItemClicked( ImGuiMouseButton_Left );
	const bool rightClick = ImGui::IsItemClicked( ImGuiMouseButton_Right );
	if ( leftGo || rightClick )
	{
		// panel px -> authored rect-local HUD px (exact inverse of toPanel),
		// clamped to the map, then the SAME tacMapToWorld the legacy path uses
		const ImVec2 m = ImGui::GetMousePos();
		Stuff::Vector2DOf<long> screen;
		screen.x = static_cast<long>(( ( m.x - p0.x ) / kx ));
		screen.y = static_cast<long>(( ( m.y - p0.y ) / ky ));
		screen.x = std::clamp(screen.x, 0L, static_cast<long>(hudW));
		screen.y = std::clamp(screen.y, 0L, static_cast<long>(hudH));

		glm::vec3 world;
		tacMapToWorld( screen, static_cast<int>(hudW), static_cast<int>(hudH), world );

		if ( leftClick || rightClick )
		{
			// witness line (slice discipline, cf. [HUD-TABS v1]): proves the
			// ImGui hit-test -> tacMapToWorld -> dispatch chain fired
			const glm::vec3 camBefore = eye ? eye->getPosition() : glm::vec3( 0.f, 0.f, 0.f );
			fprintf( stderr, "[HUD-TACMAP v1] %s-click panel=(%ld,%ld) -> world=(%.1f,%.1f) cam_before=(%.1f,%.1f)\n",
					 leftClick ? "left" : "right", screen.x, screen.y,
					 world.x, world.y, camBefore.x, camBefore.y );
		}

		const bool airstrike =
			MissionInterfaceManager::instance()->getControlGui()->isAddingAirstrike()
			&& MissionInterfaceManager::instance()->getControlGui()->isButtonPressed( ControlGui::SENSOR_PROBE );
		if ( airstrike )
		{
			if ( leftClick )
				MissionInterfaceManager::instance()->doMove( world );
		}
		else if ( leftGo )
		{
			// click OR drag: continuous camera pan while held (click-to-move
			// parity on the initial press)
			eye->setPosition( world, false );
			(static_cast<GameCamera*>((eye)))->setTarget( nullptr );
		}
		else if ( rightClick && useLeftRightMouseProfile )
		{
			MissionInterfaceManager::instance()->doMove( world );
		}
	}

	HudImGui::endPanel();
	return true;
}

void GameTacMap::worldToTacMap( glm::vec3& world, gos_VERTEX& tac )
{
	TacMap::worldToTacMap( world, left, top, right - left, bottom - top, tac );
}	
void GameTacMap::initBuildings( unsigned char* data, int size )
{
	if ( data && size >= static_cast<int>(sizeof(int32_t)) )
	{
		int32_t* pData = reinterpret_cast<int32_t*>(data);
		buildingCount = *pData++;

		// Bound the count by what the packet actually holds (2 int32s per
		// building); a corrupt/short-read packet must not drive the walk
		// below off the end of the buffer.
		const int32_t maxCount = (size - static_cast<int>(sizeof(int32_t))) / (2 * static_cast<int>(sizeof(int32_t)));
		if ( buildingCount < 0 || buildingCount > maxCount )
		{
			printf("[TACMAP] initBuildings: buildingCount=%d exceeds packet capacity %d (size=%d) -- clamping to 0\n",
				buildingCount, static_cast<int>(maxCount), size);
			buildingCount = 0;
		}

		if (buildingCount)
		{
			buildingPoints = std::make_unique_for_overwrite<gos_VERTEX[]>(buildingCount);
			gos_VERTEX* pTmp = buildingPoints.get();

			for ( int i = 0; i < buildingCount; ++i, pTmp++)
			{
				pTmp->x = *pData++ + left;
				pTmp->y = *pData++ + top;
				pTmp->z = 0;
				pTmp->argb = BUILDING_COLOR;
				pTmp->frgb = 0;
				pTmp->rhw = .5;
				pTmp->u = 0.f;
				pTmp->v = 0.f;
			}
		}
	}
}

void GameTacMap::drawSensor( const glm::vec3& pos, float radius, long color )
{
	if ( color == 0 )
		return;
	gos_VERTEX sqare[4];

	if ( radius > 1 )
		radius += land->metersPerCell * 6.f; // a little fudge

	radius *= (static_cast<float>((right - left)))/(land->metersPerCell * land->realVerticesMapSide * 3.f);
	if (TacMap::rotate45)
		radius *= 1.41421356237f;

	for (auto & sqareElem : sqare)
	{
		sqareElem.z = 0;
		sqareElem.rhw = .5;
		sqareElem.argb = color;
		sqareElem.frgb = 0;
	}

	worldToTacMap( (glm::vec3&)pos, sqare[0] );

	sqare[1].x = sqare[0].x;
	sqare[1].y = sqare[0].y + 1;

	sqare[2].x = sqare[0].x + 1;
	sqare[2].y = sqare[0].y;

	sqare[3].x = sqare[0].x + 1;
	sqare[3].y = sqare[0].y + 1;

	// need to draw that round thing
	Stuff::Vector2DOf< long > center;
	Stuff::Vector2DOf< long > radii;
	center.x = float2long(sqare[1].x);
	center.y = float2long(sqare[1].y);
	radii.x = 2.0f * float2long(radius+.5);
	radii.y = 2.0f * float2long(radius+.5);


	EllipseElement circle( center, radii, color, 0 ); 
	GUI_RECT rect = { left, top, right, bottom };
	circle.setClip( rect );

	circle.draw();


}

void GameTacMap::drawBlip( const glm::vec3& pos, long color, int type )
{
	if ( color == 0 )
		return;
	gos_VERTEX triangle[4];

	gos_SetRenderState( gos_State_AlphaTest, 1);
	gos_SetRenderState( gos_State_Specular, 0);
	gos_SetRenderState( gos_State_Dither, 1);
	gos_SetRenderState( gos_State_Filter, gos_FilterBiLinear);
	gos_SetRenderState( gos_State_ZCompare, 0);
	gos_SetRenderState(	gos_State_ZWrite, 0);
	unsigned long gosID = mc2::textures::sourceId( blipHandle );
	gos_SetRenderState( gos_State_Texture, gosID );

	for (auto & triangleElem : triangle)
	{
		triangleElem.z = 0;
		triangleElem.rhw = .5;
		triangleElem.argb = color;
		triangleElem.frgb = 0;
		triangleElem.u = 0.f;
		triangleElem.v = 0.f;
	}

	

	worldToTacMap( (glm::vec3&)pos, triangle[0] );
	triangle[0].x -= 2.f;
	triangle[1].x = triangle[0].x;
	triangle[2].x = triangle[3].x = triangle[0].x + 4.1f;
	triangle[0].y -= 2.f;
	triangle[3].y = triangle[0].y;
	triangle[1].y = triangle[2].y = triangle[0].y + 4.1f;
	triangle[2].u = triangle[3].u = .250001f;
	triangle[1].v = triangle[2].v = .250001f;

	gos_DrawQuads( triangle, 4 );
}

// ACCESS-02: the IffShapes cue around one blip (legacy path), in the blip's colour, on the same centre drawBlip uses.
void GameTacMap::drawCue( const glm::vec3& pos, unsigned char relation, unsigned long color )
{
	if ( color == 0 )
		return;
	gos_VERTEX centre;
	worldToTacMap( const_cast<glm::vec3&>( pos ), centre );
	mc2::iff::Segment seg[4];
	const int n = mc2::iff::cueSegments( mc2::iff::cueFor( static_cast<mc2::iff::Relation>( relation ) ), centre.x + .05f, centre.y + .05f, 2.05f, seg );
	if ( n == 0 )
		return;
	gos_SetRenderState( gos_State_Texture, 0 );
	gos_VERTEX ln[2];
	for ( auto& v : ln ) { v.z = 0; v.rhw = .5f; v.argb = color; v.frgb = 0; v.u = v.v = 0; }
	for ( int s = 0; s < n; ++s )
	{
		ln[0].x = seg[s].x0; ln[0].y = seg[s].y0; ln[1].x = seg[s].x1; ln[1].y = seg[s].y1;
		gos_DrawLines( ln, 2 );
	}
}

// ACCESS-06: move pending alert calls onto the map (the pilot's unit from the published HUD snapshot; a pilot with no
// unit on the snapshot is dropped), expire old pings, and return the live ones. Main thread, once per tac-map draw.
const std::vector<mc2::alerts::Ping>& GameTacMap::refreshAlertPings()
{
	auto& pings = mc2::alerts::hudPings();
	auto& pending = mc2::alerts::pendingPilots();
	if ( !mc2::options::runtimePreferences().alertPings )   // switched off: nothing queued or live survives
	{
		pending.clear();
		pings.clear();
		return pings.pings();
	}
	const double now = gos_GetElapsedTime( 1 );
	if ( !pending.empty() )
	{
		const auto& movers = mc2::render_view::hud().movers;
		for ( const auto& req : pending )
		{
			if ( now - req.when >= mc2::alerts::kLifeSeconds )   // ran out while the map was closed
				continue;
			for ( const auto& row : movers )
				if ( row.pilot == req.pilot && row.friendly )   // the radio hook asks for home-team pilots only
				{
					pings.push( req.pilot, req.x, req.y, req.z, req.when );
					break;
				}
		}
		pending.clear();
	}
	pings.expire( now );
	return pings.pings();
}

// ACCESS-06: one alert ping on the legacy path: an amber ring around the unit, growing and fading (16 line segments).
void GameTacMap::drawPing( const mc2::alerts::Ping& ping )
{
	glm::vec3 world( ping.x, ping.y, ping.z );
	gos_VERTEX centre;
	worldToTacMap( world, centre );
	const double age = gos_GetElapsedTime( 1 ) - ping.born;
	const float r = mc2::alerts::radiusAt( age );
	const unsigned long alpha = static_cast<unsigned long>( 255.f * mc2::alerts::alphaAt( age ) );
	gos_SetRenderState( gos_State_Texture, 0 );
	gos_VERTEX ln[2];
	for ( auto& v : ln ) { v.z = 0; v.rhw = .5f; v.argb = ( alpha << 24 ) | 0x00ffb000; v.frgb = 0; v.u = v.v = 0; }
	constexpr int kSegments = 16;
	for ( int s = 0; s < kSegments; ++s )
	{
		const float a0 = 6.2831853f * s / kSegments, a1 = 6.2831853f * ( s + 1 ) / kSegments;
		ln[0].x = centre.x + r * std::cos( a0 ); ln[0].y = centre.y + r * std::sin( a0 );
		ln[1].x = centre.x + r * std::cos( a1 ); ln[1].y = centre.y + r * std::sin( a1 );
		gos_DrawLines( ln, 2 );
	}
}

void GameTacMap::drawPilotRadar( ImDrawList* dl, float x, float y, float size, const glm::vec3& centre, glm::vec2 heading, float rangeMeters, float coneHalfDeg )
{
	const float R = rangeMeters * worldUnitsPerMeter;
	if ( R <= 0.0f || size <= 0.0f || bmpWidth <= 0 || bmpHeight <= 0 || !land ) return;
	const glm::vec2 fwd = heading, rgt( heading.y, -heading.x );   // x east, y north: the right of a heading
	dl->AddRectFilled( ImVec2( x, y ), ImVec2( x + size, y + size ), IM_COL32( 0, 0, 0, 170 ) );
	const uint64_t mapTex = gos_GetUiTextureId( textureHandle );
	if ( mapTex )
	{
		// The same UV window the minimap draws (renderImGui); each screen corner maps through worldToTacMap so the map rotates with the heading.
		const float u0 = 2.f / static_cast<float>(bmpWidth), v0 = 2.f / static_cast<float>(bmpWidth);
		const float u1 = 128.f / static_cast<float>(bmpWidth), v1 = 128.f / static_cast<float>(bmpHeight);
		auto uv = [&]( float lx, float ly ) {
			glm::vec3 w( centre.x + rgt.x * lx + fwd.x * ly, centre.y + rgt.y * lx + fwd.y * ly, centre.z );
			gos_VERTEX t;
			TacMap::worldToTacMap( w, 0, 0, 4096, 4096, t );
			return ImVec2( u0 + t.x / 4096.0f * ( u1 - u0 ), v0 + t.y / 4096.0f * ( v1 - v0 ) );
		};
		dl->AddImageQuad( static_cast<ImTextureID>(static_cast<intptr_t>(mapTex)), ImVec2( x, y ), ImVec2( x + size, y ), ImVec2( x + size, y + size ), ImVec2( x, y + size ),
			uv( -R, R ), uv( R, R ), uv( R, -R ), uv( -R, -R ), IM_COL32( 255, 255, 255, 235 ) );
	}
	dl->PushClipRect( ImVec2( x, y ), ImVec2( x + size, y + size ), true );
	const ImVec2 mid( x + size * 0.5f, y + size * 0.5f );
	const float cone = coneHalfDeg * 0.017453292f, reach = size * 0.5f;
	dl->AddTriangleFilled( mid, ImVec2( mid.x - std::sin( cone ) * reach * 1.4f, mid.y - std::cos( cone ) * reach * 1.4f ), ImVec2( mid.x + std::sin( cone ) * reach * 1.4f, mid.y - std::cos( cone ) * reach * 1.4f ), IM_COL32( 255, 255, 255, 40 ) );
	dl->AddLine( mid, ImVec2( mid.x - std::sin( cone ) * reach * 1.4f, mid.y - std::cos( cone ) * reach * 1.4f ), IM_COL32( 255, 255, 255, 140 ), 1.0f );
	dl->AddLine( mid, ImVec2( mid.x + std::sin( cone ) * reach * 1.4f, mid.y - std::cos( cone ) * reach * 1.4f ), IM_COL32( 255, 255, 255, 140 ), 1.0f );
	if ( ObjectManager && Team::home )
		for ( long i = 0, n = ObjectManager->getNumMovers(); i < n; ++i )
		{
			MoverPtr m = ObjectManager->getMover( i );
			if ( !m || m->sensorHiddenByScript() || !mc2::pilot::liveContact( m->isDestroyed(), m->isDisabled() ) ) continue;
			const bool ours = m->getTeamId() == Team::home->id;
			if ( !ours && !m->contactView.blip ) continue;   // an enemy shows only while a sensor holds it
			const float dx = m->getPosition().x - centre.x, dy = m->getPosition().y - centre.y;
			const float lx = dx * rgt.x + dy * rgt.y, ly = dx * fwd.x + dy * fwd.y;
			if ( std::fabs( lx ) > R || std::fabs( ly ) > R ) continue;
			const ImVec2 p( mid.x + lx / R * reach, mid.y - ly / R * reach );
			const float s = size * 0.025f + 1.5f;
			dl->AddRectFilled( ImVec2( p.x - s, p.y - s ), ImVec2( p.x + s, p.y + s ), ours ? IM_COL32( 90, 240, 120, 255 ) : IM_COL32( 255, 60, 50, 255 ) );
		}
	for (const auto& pin : mc2::render_view::hud().fieldMarkers) {
		const glm::vec2 delta(pin.position - centre);
		const float right = glm::dot(delta, rgt) / R, ahead = glm::dot(delta, fwd) / R;
		const float extent = std::max(std::abs(right), std::abs(ahead));
		if (extent > 1 && !pin.primary) continue;
		const float scale = reach * 0.88f / std::max(0.88f, extent);
		const auto label = ImGui::CalcTextSize(pin.markerText.c_str());
		dl->AddText(ImVec2(mid.x + right * scale - label.x / 2, mid.y - ahead * scale - label.y / 2),
			pin.primary ? IM_COL32(255, 225, 60, 255) : IM_COL32(110, 210, 255, 255), pin.markerText.c_str());
	}
	dl->PopClipRect();
	const float a = size * 0.045f;
	dl->AddTriangleFilled( ImVec2( mid.x, mid.y - a * 1.4f ), ImVec2( mid.x - a, mid.y + a ), ImVec2( mid.x + a, mid.y + a ), IM_COL32( 255, 255, 255, 255 ) );
	dl->AddRect( ImVec2( x, y ), ImVec2( x + size, y + size ), IM_COL32( 160, 220, 175, 230 ), 0.0f, 0, 2.0f );
}

void GameTacMap::setPos( const GUI_RECT& newPos )
{
	left = newPos.left;
	right = newPos.right;
	top = newPos.top;
	bottom = newPos.bottom;
}



//*************************************************************************************************
// end of file ( TacMap.cpp )

//*************************************************************************************************
// end of file ( gameTacMap.cpp )
