#include "mc2_czstring.h"
#include "render_view.h"
#include "../RenderCore/TextureService.h"
#include "../GameOS/gameos/ui_texture.h"
#include "../mclib/texture_assets.h"
 #define MECHICON_CPP
/*************************************************************************************************\
MechIcon.cpp			: Implementation of the MechIcon component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"mechicon.h"
#include "icon_registry.h"
#include "mechicon_package_hud.h"
#include "unit_icon_map.h"
#include <mdspan>
#include <optional>
#include <vector>
#include "../GameOS/gameos/texture_decode.h"
#include "mc2fmt.h"
#include"mover.h"
#include"utilities.h"
#include"mech.h"
#include"gvehicl.h"
#include"gamecam.h"
#include"controlgui.h"
#include"gamesound.h"
#include"platform_windows.h"
#include "Gates/gate.h"
#include "Gates/render_options.h"   // PilotHealthBar: the pilot pips are a player option
#include "order_feedback.h"
#include <algorithm>
#include "package_chassis.h"
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include "mc2fmt.h"

#ifndef MISSION_H
#include"mission.h"
#endif

#ifndef MULTPLYR_H
#include"multplyr.h"
#endif

// Damage images have packed rectangles; their slots are independent of source icon keys.
static TEXTUREPTR lockIconPage(unsigned long handle)
{
    TEXTUREPTR page{};
    gos_LockTexture(handle, 0, 0, &page);
    return page;
}

// A mod-referenced stub ObjectType can carry no appearance name; the icon lookup takes "" (no named icon) instead of a null string.
static const char* iconAppearanceName(Mover* mover)
{
    auto* type = mover ? mover->getObjectType() : nullptr;
    const char* name = type ? type->getAppearanceTypeName() : nullptr;
    return name ? name : "";
}

static const char* hudSheet(bool vehicle)
{
    return unit_icons::hudIconSource(Environment.drawableWidth, Environment.screenWidth, vehicle).sheet;
}

std::unique_ptr<StaticInfo>		ForceGroupIcon::jumpJetIcon = nullptr;

std::unique_ptr<MC2Movie>	ForceGroupIcon::bMovie = nullptr;
DWORD ForceGroupIcon::pilotVideoTexture = 0;
MechWarrior*	ForceGroupIcon::pilotVideoPilot = nullptr;


float			ForceGroupIcon::unitIconX = 32;
float			ForceGroupIcon::unitIconY = 38;
long			ForceGroupIcon::pilotTextTop[17] = {0};


DWORD ForceGroupIcon::damageColors[4][3] = 
		{ 194u << 16 | 229u << 8 | 255u | 0xff << 24,	92u << 16 | 150u << 8 | 194u | 0xff << 24, 0u << 16 | 83u << 8 | 146u | 0xff << 24,
		  248u << 16 | 241u << 8 | 193u | 0xff << 24,	248u << 16 | 206u << 8 | 31u | 0xff << 24, 139u << 16 | 114u << 8 | 0u | 0xff << 24,
		  248u << 16 | 193u << 8 | 193u | 0xff << 24,	248u << 16 | 31u << 8 | 31u | 0xff << 24, 139u << 16 | 0u << 8 | 0u | 0xff << 24,
		  94u << 16 | 101u << 8 | 101u | 0xff << 24,	56u << 16 | 64u << 8 | 64u | 0xff << 24, 26u << 16 | 33u << 8 | 33u | 0xff << 24
		};

DWORD ForceGroupIcon::ForceGroupColors[11] = {
		0xff005392,
		0xffC66600,
		0xff6E7C00,
		0xffB70000,
		0xff620053,
		0xffD8AD00,
		0xff8B00BE,
		0xffFF0000,
		0xffFF8A00,
		0xff0091FF,
		0xff505050

 };

// The sheet paints each body location in one shade family with the location number added to the red channel (the damage
// recolour matches on it). Where two different locations touch, clear the pixel so the segments read as separate pieces.
static std::optional<int> damageLocationCode( DWORD px, const DWORD (*colors)[3] )
{
	if ( !(px >> 24) )
		return std::nullopt;
	for ( int ci = 0; ci < 3; ++ci )
	{
		const DWORD base = colors[0][ci];
		if ( (px & 0xff00ffff) == (base & 0xff00ffff) )
		{
			const int d = static_cast<int>((px >> 16) & 0xff) - static_cast<int>((base >> 16) & 0xff);
			if ( d >= 0 && d < 8 )
				return d;
		}
	}
	return std::nullopt;
}

static void carveDamageGaps( DWORD* dest, long pitch, int w, int h, const DWORD (*colors)[3] )
{
	std::mdspan<DWORD, std::dextents<size_t, 2>> px( dest, static_cast<size_t>(h), static_cast<size_t>(pitch) );
	std::vector<std::pair<int, int>> cut;
	for ( int y = 0; y + 1 < h; ++y )
		for ( int x = 0; x + 1 < w; ++x )
		{
			const auto c = damageLocationCode( px[y, x], colors );
			if ( !c )
				continue;
			const auto r = damageLocationCode( px[y, x + 1], colors );
			const auto b = damageLocationCode( px[y + 1, x], colors );
			if ( ( r && *r != *c ) || ( b && *b != *c ) )
				cut.emplace_back( y, x );
		}
	for ( const auto& [y, x] : cut )
		px[y, x] = 0;
}

// One part map per icon slot, made when the slot's icon is blitted; damage states are painted from it.
// Never destroyed: the pilot-mode icons are statics of another file and free their slot at exit, after a static map would be gone.
static std::map<unsigned long, unit_icon_map::PartMap>& partMaps()
{
	static auto* const maps = new std::map<unsigned long, unit_icon_map::PartMap>;
	return *maps;
}

static const uint32_t (*mapColors( const DWORD (*colors)[3] ))[3]
{
	return reinterpret_cast<const uint32_t (*)[3]>( colors );
}

// The unscaled picture the blit drew from (empty for a package strip, which is sampled by nearest pixel already).
static const unit_icon_map::Source* sourceView( const unit_icons::Icon& icon )
{
	static thread_local unit_icon_map::Source view;
	view = { reinterpret_cast<const uint32_t*>( icon.pixels.data() ), icon.width, icon.height };
	return icon.pixels.empty() ? nullptr : &view;
}

// Repaint one part from its slot's map in the state damage[part]; art with no part colours at all takes the worst state of
// damage[first..last] on its whole figure.
static void paintDamagePart( unsigned long index, DWORD* dest, long pitch, int part, const char* damage, int first, int last, const DWORD (*colors)[3] )
{
	const auto it = partMaps().find( index );
	if ( it == partMaps().end() )
		return;
	const auto& map = it->second;
	int state = damage[part];
	if ( map.whole )
		state = *std::max_element( damage + first, damage + last + 1 );
	unit_icon_map::paintPart( map, reinterpret_cast<uint32_t*>( dest ), pitch, map.whole ? 0 : part, state, mapColors( colors ) );
}

ForceGroupIcon::AnimationInfo ForceGroupIcon::animationInfos[NUM_DEATH_INFOS] =
{
	0.f, 0,
	2.5f, 0, 
	5.0f, 0x7fff0000, 
	5.35f, 0x7fff0000,
	6.0f, 0xff000000,
	6.5f, 0xff000000

};

bool ForceGroupIcon::s_slotUsed[240] = { 0 };

gos_VERTEX ForceGroupIcon::	bmpLocation[17][5]  = {0}; // in screen coords

GUI_RECT ForceGroupIcon:: textArea[17]  = {0};
GUI_RECT ForceGroupIcon:: pilotRect[17]  = {0};
GUI_RECT ForceGroupIcon:: selectionRect[17]  = {0};
GUI_RECT ForceGroupIcon:: healthBar[17]  = {0};

float ForceGroupIcon::	pilotLocation[17][4]  = {0};

std::unique_ptr<aFont> ForceGroupIcon::gosFontHandle = nullptr;

int ForceGroupIcon::curScreenWidth = 800;


ForceGroupIcon::ForceGroupIcon(  )
{
	unit = nullptr;
	bDrawBack = 0;
	backDamageIndex = -1;
	damageIconIndex = 0;

	locationIndex = 0;

	bool bFound = 0;

	for ( int index = 0; index < 240; index++ )
	{
		if ( !s_slotUsed[ index ] )
		{
			damageIconIndex = index;
			s_slotUsed[index] = 1;
			bFound = 1;
			break;
		}
	}

	
	Assert( bFound, bFound, "out of space for icon textures" );

	deathAnimationTime = 0.0;
	msgPlayTime = 0.0f;
	
}

void ForceGroupIcon::resetResolution(bool bForce)
{
	if ( curScreenWidth !=  Environment.screenWidth || bForce )
	{
		setIconVariables();
	}

	curScreenWidth = Environment.screenWidth;
}

void ForceGroupIcon::swapResolutions( bool bForce )
{
	resetResolution(bForce);
	init( unit );
}

ForceGroupIcon::~ForceGroupIcon()
{

	if (pilotVideoPilot && unit && pilotVideoPilot == unit->getPilot() )
	{
		if ( bMovie )
		{
			bMovie.reset();
			bMovie = nullptr;
			pilotVideoTexture = 0;
		}
		pilotVideoPilot = nullptr;
	}
	s_slotUsed[damageIconIndex] = 0;
	partMaps().erase( damageIconIndex );

	if ( backDamageIndex != -1 )
	{
		s_slotUsed[ backDamageIndex ] = 0;
		partMaps().erase( backDamageIndex );
	}
}

void ForceGroupIcon::init( FitIniFile& file, int which )
{
	char buffer[256];
	(*std::format_to_n( buffer, sizeof(buffer) - 1, "MechIcon{:d}", mc2::fmt::as_i32(which) ).out = '\0');
	if ( NO_ERR != file.seekBlock( buffer ) )
		Assert( 0, 0, "couldn't find the icon" );

	if ( !gosFontHandle )
		gosFontHandle = std::make_unique<aFont>();

	file.readIdLong( "TextAReaLeft", 	textArea[which].left );
	file.readIdLong( "TextAreaRight", 	textArea[which].right );
	file.readIdLong( "TextAReaTop", 	textArea[which].top );
	file.readIdLong( "TextAreaBottom", 	textArea[which].bottom );
	
	textArea[which].left	+= ControlGui::hiResOffsetX;
	textArea[which].right	+= ControlGui::hiResOffsetX; 
	textArea[which].top     += ControlGui::hiResOffsetY; 
	textArea[which].bottom  += ControlGui::hiResOffsetY; 

	file.readIdLong( "PilotTextTop", 	pilotTextTop[which] );
	
	pilotTextTop[which] += ControlGui::hiResOffsetY;  

	long left, right, top, bottom;
	file.readIdLong( "MechIconAreaLeft", 	left );
	file.readIdLong( "MechIconArearight", 	right );
	file.readIdLong( "MechIconAreaTop", 	top );
	file.readIdLong( "MechIconAreaBottom", 	bottom );
	
	left	+= ControlGui::hiResOffsetX;
	right   += ControlGui::hiResOffsetX;
	top     += ControlGui::hiResOffsetY;
	bottom  += ControlGui::hiResOffsetY;

	for ( int i = 0; i < 4; i++ )
	{
		bmpLocation[which][i].x = left;
		bmpLocation[which][i].y = top;
		bmpLocation[which][i].argb = 0xffffffff;
		bmpLocation[which][i].rhw = 0.5;
	}

	bmpLocation[which][2].x = bmpLocation[which][3].x = right;
	bmpLocation[which][1].y = bmpLocation[which][2].y = bottom;

	bmpLocation[which][4] = bmpLocation[which][0];

	file.readIdLong( "PilotAreaLeft", 	left );
	file.readIdLong( "PilotAreaRight",	right );
	file.readIdLong( "PilotAreaTop", 	top );
	file.readIdLong( "PilotAreaBottom", bottom );

	left	+= ControlGui::hiResOffsetX;
	right   += ControlGui::hiResOffsetX;
	top     += ControlGui::hiResOffsetY;
	bottom  += ControlGui::hiResOffsetY;


	pilotLocation[which][0] = left;
	pilotLocation[which][1] = top;
	pilotLocation[which][2] = right;
	pilotLocation[which][3] = bottom;
	
	file.readIdLong( "PilotRectLeft", 	pilotRect[which].left );
	file.readIdLong( "PilotRectRight", 	pilotRect[which].right );
	file.readIdLong( "PilotRectTop", 	pilotRect[which].top );
	file.readIdLong( "PilotRectBottom", pilotRect[which].bottom );
	
	pilotRect[which].left		+= ControlGui::hiResOffsetX;
	pilotRect[which].right      += ControlGui::hiResOffsetX;
	pilotRect[which].top        += ControlGui::hiResOffsetY;
	pilotRect[which].bottom     += ControlGui::hiResOffsetY;

	file.readIdLong( "SelectionRectLeft", 	selectionRect[which].left );
	file.readIdLong( "SelectionRectRight", 	selectionRect[which].right );
	file.readIdLong( "SelectionRectTop", 	selectionRect[which].top );
	file.readIdLong( "SelectionRectBottom", selectionRect[which].bottom );
	
	selectionRect[which].left   += ControlGui::hiResOffsetX;
	selectionRect[which].right  += ControlGui::hiResOffsetX;
	selectionRect[which].top    += ControlGui::hiResOffsetY;
	selectionRect[which].bottom += ControlGui::hiResOffsetY;

	file.readIdLong( "HealthBarLeft", 	healthBar[which].left );
	file.readIdLong( "HealthBarRight", 	healthBar[which].right );
	file.readIdLong( "HealthBarTop", 	healthBar[which].top );
	file.readIdLong( "HealthBarBottom", healthBar[which].bottom );
	
	healthBar[which].left       += ControlGui::hiResOffsetX;
	healthBar[which].right      += ControlGui::hiResOffsetX;
	healthBar[which].top        += ControlGui::hiResOffsetY;
	healthBar[which].bottom     += ControlGui::hiResOffsetY;

	if ( !jumpJetIcon )
		jumpJetIcon = std::make_unique_for_overwrite<StaticInfo>();

	jumpJetIcon->init( file, "JumpJetIcon", 0, 0 );

	
}


void MechIcon::setDrawBack(bool bSet)
{
    bDrawBack = bSet;
    if (!bSet) return;
    if (backDamageIndex == -1) {
        for (int index = 0; index < 240; ++index)
            if (!s_slotUsed[index]) { backDamageIndex = index; s_slotUsed[index] = true; break; }
    }
    if (backDamageIndex == -1) return;
    const auto& rect = unit_icons::damageRect(backDamageIndex);
    const auto handle = unit_icons::damageTexture(backDamageIndex);
    TEXTUREPTR page = lockIconPage(handle);
    if (!page.pTexture) return;
    DWORD* dest = page.pTexture + rect.y * page.Width + rect.x;
    unit_icons::Icon source;
    if (!mechicon_package_hud::blit(unit, unitIconX, unitIconY, true, dest, page.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY)))
        unit_icons::blit(hudSheet(false), unit->getIconPictureIndex(), true,
                         reinterpret_cast<uint32_t*>(dest), page.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY),
                         iconAppearanceName(unit), &source);
    auto rearMap = unit_icon_map::build(reinterpret_cast<const uint32_t*>(dest), page.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY), mapColors(damageColors), sourceView(source));
    std::mdspan<DWORD, std::dextents<size_t, 2>> pixels(page.pTexture, page.Height, page.Width);
    // Only the rear torso colours belong in the back paperdoll.
    for (int y = 0; y < unitIconY; ++y)
        for (int x = 0; x < unitIconX; ++x) {
            DWORD& pixel = pixels[rect.y + y, rect.x + x];
            // The grey/magenta outline survives resampling only approximately (a shrink averages
            // its edge pixels), so it is matched by hue and alpha rather than exact value; an
            // exact match dropped the whole outline and left a tiny rear torso.
            const long pa = static_cast<long>(pixel >> 24), pr = (pixel >> 16) & 0xff, pg = (pixel >> 8) & 0xff, pb = pixel & 0xff;
            const bool grey = pr < 0x70 && std::abs(pr - pg) <= 6 && std::abs(pg - pb) <= 6;
            const bool magenta = pr > 0xc0 && pb > 0xc0 && pg < 0x40;
            // A blended pixel of the torso (a scaled icon) belongs to it as well: it has a part in the map.
            const auto rearPart = rearMap.part[static_cast<size_t>(y) * rearMap.width + x];
            const bool torso = rearMap.whole ? rearPart != unit_icon_map::kNoPart : ( rearPart >= 4 && rearPart <= 7 );
            bool draw = (pa >= 0x40 && ( grey || magenta )) || torso;
            for (int ci = 0; ci < 3; ++ci) {
                const long first = (damageColors[0][ci] >> 16) + 4;
                if (static_cast<long>(pixel >> 16) >= first && static_cast<long>(pixel >> 16) <= first + 3) draw = true;
            }
            if (!draw) pixel = 0;
        }
    unit_icon_map::recapture(rearMap, reinterpret_cast<const uint32_t*>(dest), page.Width);
    partMaps()[backDamageIndex] = std::move(rearMap);
    gos_UnLockTexture(handle);
}

bool ForceGroupIcon::inRegion( int x, int y )
{
	return ( x >= selectionRect[locationIndex].left && x <= selectionRect[locationIndex].right &&
			y >= selectionRect[locationIndex].top && y <= selectionRect[locationIndex].bottom );
}

void ForceGroupIcon::rightClick()
{
	(static_cast<GameCamera*>(eye))->setTarget( unit );
}

void ForceGroupIcon::click( bool shiftDn )
{
	if ( shiftDn && !unit->isSelected() )
	{
		unit->setSelected( true );
	}
	else if ( !shiftDn )
	{
		unit->setSelected( true );
	}
	else
	{
		unit->setSelected( false );
	}

	soundSystem->playDigitalSample( LOG_SELECT );
}

void ForceGroupIcon::init( )
{
}

bool MechIcon::init( Mover* pMover )
{
	ForceGroupIcon::init();

	if ( !pMover )
		return 0;

	long whichMech = pMover->getIconPictureIndex();
	unit = pMover;
	bool bRetVal = init( whichMech );
	pilotIcon.setPilot( pMover->getPilot() );

	return bRetVal;


}

bool MechIcon::init( long whichIndex )
{
    setIconVariables();
    const auto& rect = unit_icons::damageRect(damageIconIndex);
    const auto handle = unit_icons::damageTexture(damageIconIndex);
    TEXTUREPTR page = lockIconPage(handle);
    if (!page.pTexture) return false;
    DWORD* const dest = page.pTexture + rect.y * page.Width + rect.x;
    unit_icons::Icon source;
    if (!mechicon_package_hud::blit(unit, unitIconX, unitIconY, false, dest, page.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY)))
        unit_icons::blit(hudSheet(false), whichIndex, false, reinterpret_cast<uint32_t*>(dest),
                         page.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY), iconAppearanceName(unit), &source);
    carveDamageGaps(dest, page.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY), damageColors);
    partMaps()[damageIconIndex] = unit_icon_map::build(reinterpret_cast<const uint32_t*>(dest), page.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY), mapColors(damageColors), sourceView(source));
    gos_UnLockTexture(handle);

	for ( int i = 0; i < 5; ++i )
	{
		bmpLocation[locationIndex][i].argb = 0xffffffff;
		bmpLocation[locationIndex][i].frgb = 0;
		bmpLocation[locationIndex][i].rhw = .5;
		bmpLocation[locationIndex][i].u = 0.;
		bmpLocation[locationIndex][i].v = 0.;
		bmpLocation[locationIndex][i].z = 0.;
	}

	memset( damage, 0, 8 );
	memset( backDamage, 0, 8 );

	return true;

	
}

void MechIcon::update()
{
	// need to check object's status here
	char newDamage[8];
	char rearDamage[8];

	memset( newDamage, 0, 8 );
	memset( rearDamage, 0, 8 );

	// do check against armor location
	ArmorLocation armor = unit->armor[MECH_ARMOR_LOCATION_HEAD];
	float tmp = armor.curArmor/static_cast<float>(armor.maxArmor);
	if (unit->body[MECH_BODY_LOCATION_HEAD].damageState == IS_DAMAGE_DESTROYED)
		tmp = -1.0f;

	float backTmp = 0;

	if ( tmp < .0 )
		newDamage[7] = 3;
	else if ( tmp < .3 )
		newDamage[7] = 2;
	else if ( tmp < .6 )
		newDamage[7] = 1;

	tmp = unit->armor[MECH_ARMOR_LOCATION_CTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_CTORSO].maxArmor);
	if ( !bDrawBack )
	{
		if ( static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor) )
			tmp += unit->armor[MECH_ARMOR_LOCATION_RCTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor);
		tmp/= 2.f;
	}
	else
	{
		backTmp = unit->armor[MECH_ARMOR_LOCATION_RCTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor);
	}
	
	if (unit->body[MECH_BODY_LOCATION_CTORSO].damageState == IS_DAMAGE_DESTROYED)
	{
		tmp = -1.0f;
		backTmp = -1.0f;
	}

	if ( tmp < .0 )
		newDamage[6] = 3;
	else if ( tmp < .3 )
		newDamage[6] = 2;
	else if ( tmp < .6 )
		newDamage[6] = 1;

	if ( backTmp < .0 )
		rearDamage[6] = 3;
	else if ( backTmp < .3 )
		rearDamage[6] = 2;
	else if ( backTmp < .6 )
		rearDamage[6] = 1;


	tmp = unit->armor[MECH_ARMOR_LOCATION_LTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_LTORSO].maxArmor);
	if ( !bDrawBack )
	{
		if ( static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor) )
			tmp += unit->armor[MECH_ARMOR_LOCATION_RLTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor);
		tmp/= 2.f;
	}
	else
	{
		backTmp = unit->armor[MECH_ARMOR_LOCATION_RLTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor);

	}

	if (bMovie)
	{
		bool result = bMovie->update();
		if (result)
		{
			bMovie.reset();
			bMovie = nullptr;
		}
	}

	if (unit->body[MECH_BODY_LOCATION_LTORSO].damageState == IS_DAMAGE_DESTROYED)
	{
		tmp = -1.0f;
		backTmp = -1.0f;
	}

	if ( tmp < .0 )
		newDamage[5] = 3;
	else if ( tmp < .3 )
		newDamage[5] = 2;
	else if ( tmp < .6 )
		newDamage[5] = 1;

	if ( backTmp < .0 )
		rearDamage[5] = 3;
	else if ( backTmp < .3 )
		rearDamage[5] = 2;
	else if ( backTmp < .5 )
		rearDamage[5] = 1;


	tmp = unit->armor[MECH_ARMOR_LOCATION_RTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RTORSO].maxArmor);
	if ( !bDrawBack )
	{
		if ( static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor) )
			tmp += unit->armor[MECH_ARMOR_LOCATION_RRTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor);
		tmp/= 2.f;
	}
	else
	{
		backTmp = unit->armor[MECH_ARMOR_LOCATION_RRTORSO].curArmor/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor);
	}
	
	if (unit->body[MECH_BODY_LOCATION_RTORSO].damageState == IS_DAMAGE_DESTROYED)
	{
		tmp = -1.0f;
		backTmp = -1.0f;
	}

	if ( tmp < .0 )
		newDamage[4] = 3;
	else if ( tmp < .3 )
		newDamage[4] = 2;
	else if ( tmp < .6 )
		newDamage[4] = 1;

	if ( backTmp < .0 )
		rearDamage[4] = 3;
	else if ( backTmp < .3 )
		rearDamage[4] = 2;
	else if ( backTmp < .4 )
		rearDamage[4] = 1;


	armor = unit->armor[MECH_ARMOR_LOCATION_LLEG];
	tmp = armor.curArmor/static_cast<float>(armor.maxArmor);
	if (unit->body[MECH_BODY_LOCATION_LLEG].damageState == IS_DAMAGE_DESTROYED)
	{
		tmp = -1.0f;
	}

	if ( tmp < .0 )
		newDamage[0] = 3;
	else if ( tmp < .3 )
		newDamage[0] = 2;
	else if ( tmp < .6 )
		newDamage[0] = 1;

	armor = unit->armor[MECH_ARMOR_LOCATION_RLEG];
	tmp = armor.curArmor/static_cast<float>(armor.maxArmor);
	if (unit->body[MECH_BODY_LOCATION_RLEG].damageState == IS_DAMAGE_DESTROYED)
	{
		tmp = -1.0f;
	}

	if ( tmp < .0 )
		newDamage[1] = 3;
	else if ( tmp < .3 )
		newDamage[1] = 2;
	else if ( tmp < .6 )
		newDamage[1] = 1;

	armor = unit->armor[MECH_ARMOR_LOCATION_LARM];
	tmp = armor.curArmor/static_cast<float>(armor.maxArmor);
	if (unit->body[MECH_BODY_LOCATION_LARM].damageState == IS_DAMAGE_DESTROYED)
	{
		tmp = -1.0f;
	}

	if ( tmp < .0 )
		newDamage[2] = 3;
	else if ( tmp < .3 )
		newDamage[2] = 2;
	else if ( tmp < .6 )
		newDamage[2] = 1;

	armor = unit->armor[MECH_ARMOR_LOCATION_RARM];
	tmp = armor.curArmor/static_cast<float>(armor.maxArmor);
	if (unit->body[MECH_BODY_LOCATION_RARM].damageState == IS_DAMAGE_DESTROYED)
	{
		tmp = -1.0f;
		backTmp = -1.0f;
	}

	if ( tmp < .0 )
		newDamage[3] = 3;
	else if ( tmp < .3 )
		newDamage[3] = 2;
	else if ( tmp < .6 )
		newDamage[3] = 1;

	doDraw( newDamage, damage, -1, damageIconIndex );
	if ( bDrawBack )
	{
		float lratio = 1.f;
		float rratio = 1.f;
		if ( static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor) )
		{
			lratio = static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RLTORSO].maxArmor)/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor);
			rratio = static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RRTORSO].maxArmor)/static_cast<float>(unit->armor[MECH_ARMOR_LOCATION_RCTORSO].maxArmor);
		}
		rearDamage[7] = .5 + (rratio * rearDamage[4] + lratio * rearDamage[5] + rearDamage[6])/(lratio + rratio + 1.f);
		backDamage[7] = .5 + (rratio * backDamage[4] + lratio * backDamage[5] + backDamage[6])/(lratio + rratio + 1.f);
		doDraw( rearDamage, backDamage, -1, backDamageIndex );
	}

}

void MechIcon::doDraw( char* newDamage, char* oldDamage, unsigned long handle, unsigned long index )
{
	int i = 0; 
	int maxToCheck = 8;
	// the rear doll holds the torso parts: 7 on the stock sheets, 4 to 6 on a strip that paints them separately
	if ( index == backDamageIndex )
		i = 4;
	const int firstPart = i;

	for ( ; i < maxToCheck; ++i )
	{
		// if damage has changeed, update that part of the icon, we really don't want to do this
		// every frame
		if ( newDamage[i] != oldDamage[i] )
		{			
            const auto& rect = unit_icons::damageRect(index);
            const auto textureHandle = unit_icons::damageTexture(index);
            TEXTUREPTR textureData = lockIconPage(textureHandle);
            if (!textureData.pTexture) continue;
            // repaint the part from the icon's part map: every pixel of it, by its own brightness
            paintDamagePart( index, textureData.pTexture + rect.y * textureData.Width + rect.x, textureData.Width, i, newDamage, firstPart, maxToCheck - 1, damageColors );

			gos_UnLockTexture(textureHandle);
		}
		oldDamage[i] = newDamage[i];
	}


}

void ForceGroupIcon::render()
{
	const auto& row = mc2::render_view::hud().mover(unit);
	if ( !unit )
		return;

	int forceGroup = -1;
	for ( int i = 0; i < 10; ++i )
	{
		if ( (row.groups & (1u << i)) )
			forceGroup = i;
	}

	
	// draw little colored background
	if ( forceGroup == 0 )
		forceGroup = 10;
	int color = forceGroup == -1 ? ForceGroupColors[10] : ForceGroupColors[forceGroup-1];
	float health = row.health;

	
	// draw pilotName
	
	GUI_RECT tmpRect = { textArea[locationIndex].left, textArea[locationIndex].top, textArea[locationIndex].right, textArea[locationIndex].bottom };
	drawRect( tmpRect, color);

	char buffer[256];
	strncpy( buffer, row.pilotName.c_str(), sizeof(buffer) - 1 );
	buffer[sizeof(buffer) - 1] = '\0';
	CharUpper( buffer );

	// Auto-shrink font size (rather than chop characters) when the pilot name
	// is too wide for the slot. PALERIDEPSYCHO etc. render in full but at a
	// smaller size. MC2 uses NEGATIVE sizes to mean "pixel height", so we
	// scale by shrinking magnitude toward zero; clamp to a legible floor.
	const int slotW = textArea[locationIndex].right - textArea[locationIndex].left - 2;
	const float origSize = static_cast<float>(gosFontHandle->getSize());
	float useSize = origSize;
	{
		gos_TextSetAttributes( gosFontHandle->getTempHandle(), 0xffffffff, useSize,
		                       true, true, false, false, 0 );
		DWORD tw = 0, th = 0;
		gos_TextStringLength( &tw, &th, buffer );
		const float minMagnitude = 8.0f;
		while ( static_cast<int>(tw) > slotW && fabsf(useSize) > minMagnitude ) {
			useSize *= 0.9f;
			gos_TextSetAttributes( gosFontHandle->getTempHandle(), 0xffffffff, useSize,
			                       true, true, false, false, 0 );
			gos_TextStringLength( &tw, &th, buffer );
		}
	}

	// Draw with the chosen (possibly shrunken) size.
	gos_TextSetAttributes( gosFontHandle->getTempHandle(), 0xffffffff, useSize,
	                       true, true, false, false, 0 );
	gos_TextSetRegion( textArea[locationIndex].left + 1,
	                   pilotTextTop[locationIndex],
	                   textArea[locationIndex].left + 1 + slotW,
	                   pilotTextTop[locationIndex] + 64 );
	gos_TextSetPosition( textArea[locationIndex].left + 1,
	                     pilotTextTop[locationIndex] );
	gos_SetHudTextGroup( locationIndex + 1 );   // the flush centres the name's ink in the blue bar
	gos_TextDraw( buffer );

	// draw the little unit icon
	renderUnitIcon( bmpLocation[locationIndex][0].x, bmpLocation[locationIndex][0].y, bmpLocation[locationIndex][2].x, bmpLocation[locationIndex][2].y );
	
	pilotIcon.render( pilotLocation[locationIndex][0], pilotLocation[locationIndex][1], pilotLocation[locationIndex][2], pilotLocation[locationIndex][3] );

	drawEmptyRect( pilotRect[locationIndex], 0xff002f55, 0xff002f55 );



	// if has jumpjets, draws jump jet icon
	if ( row.canJump )
	{
		jumpJetIcon->move( selectionRect[locationIndex].left, selectionRect[locationIndex].bottom );
		jumpJetIcon->render( );
		jumpJetIcon->move( -selectionRect[locationIndex].left, -selectionRect[locationIndex].bottom );
	}
	



	if ( unit && pilotVideoPilot == row.pilot  )
	{
		gos_VERTEX v[4];
		for (int i = 0; i < 4; i++ )
		{
			v[i] = bmpLocation[locationIndex][i];
			v[i].u = 0.f;
			v[i].v = 0.f;
		}

		v[2].x = v[3].x = pilotLocation[locationIndex][2];
		v[2].u = v[3].u = .59375;
		v[1].v = v[2].v = .828125f;

		RECT vRect;
		vRect.left 		= bmpLocation[locationIndex][1].x;
		vRect.right 	= pilotLocation[locationIndex][2];
		vRect.top 		= bmpLocation[locationIndex][3].y;
		vRect.bottom 	= bmpLocation[locationIndex][1].y;

		if ( bMovie )
		{
			if ( unit && (row.shutdown) )
			{
				bMovie->stop();
				bMovie.reset();
				bMovie = nullptr;
				pilotVideoPilot = nullptr;
			}
			else
			{
				bMovie->setRect(vRect);
				bMovie->render();
			}
		}
		else if ( pilotVideoTexture )
		{
			gos_SetRenderState( gos_State_Texture,  pilotVideoTexture );
			v[1].v = v[2].v = .4140625;

			gos_DrawQuads( v, 4 );
		}
	}


	if ( unit && (row.shutdown) )
	{
		drawRect( selectionRect[locationIndex], 0xaa000000 );
	}


	// if selected, draw white rectangle
	if ( row.selected )
	{
		drawEmptyRect( selectionRect[locationIndex], 0xffffffff, 0xffffffff );
	}

	if ( row.pilot )
	{
		if ( row.messagePlaying )
		{
			long color = 0xffffff00;
			msgPlayTime += mc2::render_view::clock().dt;
			if ( msgPlayTime > .25 )
				msgPlayTime = 0;
			if ( msgPlayTime > .125 )
				color = 0x00000000;
			drawEmptyRect( selectionRect[locationIndex], color, color );
		}
		else
			msgPlayTime = 0;
	}

	// draw dying effect
	if ( deathAnimationTime )
	{
		drawDeathEffect();
	}

	// drawn last, so no icon covers it
	drawPilotPips( row.pilotWounds, health );


}

void ForceGroupIcon::renderUnitIcon( float left, float top, float right, float bottom )
{
    float u, v, u1, v1;
    uint64_t textureId = 0;
    if (!getUnitIconTexUV(textureId, u, v, u1, v1)) return;
    const float uDelta = u1 - u, vDelta = v1 - v;
    gos_SetRenderState(gos_State_Texture, unit_icons::damageTexture(damageIconIndex));
	gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_AlphaInvAlpha);
	gos_SetRenderState( gos_State_Filter, gos_FilterNone);
	gos_SetRenderState( gos_State_AlphaTest, true);

	// owner 11-23: the paperdoll was too bright; tint it down a notch
	for ( int i = 0; i < 5; ++i )
		bmpLocation[locationIndex][i].argb = 0xffd0d0d0;

	bmpLocation[locationIndex][0].u = bmpLocation[locationIndex][1].u = u;
	bmpLocation[locationIndex][2].u = bmpLocation[locationIndex][3].u = u + uDelta;
	bmpLocation[locationIndex][0].v = bmpLocation[locationIndex][3].v = v;
	bmpLocation[locationIndex][1].v = bmpLocation[locationIndex][2].v = v + vDelta;
	
	bmpLocation[locationIndex][0].x = 	bmpLocation[locationIndex][1].x = left;
	bmpLocation[locationIndex][2].x = bmpLocation[locationIndex][3].x = right;
	bmpLocation[locationIndex][0].y = bmpLocation[locationIndex][3].y = top;
	bmpLocation[locationIndex][1].y = bmpLocation[locationIndex][2].y  = bottom;
	bmpLocation[locationIndex][4] = bmpLocation[locationIndex][0];

	gos_DrawTriangles( bmpLocation[locationIndex], 3 );
	gos_DrawTriangles( &bmpLocation[locationIndex][2], 3 );
			

}

void ForceGroupIcon::renderUnitIconBack( float left, float top, float right, float bottom )
{
    float u, v, u1, v1;
    uint64_t textureId = 0;
    if (!getUnitIconBackTexUV(textureId, u, v, u1, v1)) return;
    const float uDelta = u1 - u, vDelta = v1 - v;
    gos_SetRenderState(gos_State_Texture, unit_icons::damageTexture(backDamageIndex));
	gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_AlphaInvAlpha);
	gos_SetRenderState( gos_State_Filter, gos_FilterNone);
	gos_SetRenderState( gos_State_AlphaTest, true);

	gos_VERTEX vertices[5];

	for (auto & vertex : vertices)
	{
		vertex.argb = 0xffffffff;
		vertex.frgb = 0;
		vertex.z = 0;
		vertex.rhw = .5;
	}

	vertices[0].u = vertices[1].u = u;
	vertices[2].u = vertices[3].u = u + uDelta;
	vertices[0].v = vertices[3].v = v;
	vertices[1].v = vertices[2].v = v + vDelta;
	
	vertices[0].x = 	vertices[1].x = left;
	vertices[2].x = vertices[3].x = right;
	vertices[0].y = vertices[3].y = top;
	vertices[1].y = vertices[2].y  = bottom;
	vertices[4] = vertices[0];

	gos_DrawTriangles( vertices, 3 );
	gos_DrawTriangles( &vertices[2], 3 );
	
}
void ForceGroupIcon::renderPilotIcon( float left, float top, float right, float bottom )
{
	pilotIcon.render( left, top, right, bottom );
}

static bool damageTexUV(long slot, float width, float height, uint64_t& texture,
                        float& u0, float& v0, float& u1, float& v1)
{
    if (slot < 0) return false;
    const auto& rect = unit_icons::damageRect(slot);
    const auto handle = unit_icons::damageTexture(slot);
    GosTexels texels = gos_GetTextureTexels(handle);
    if (!texels.width || !texels.height) return false;
    u0 = (rect.x + .1f) / texels.width; v0 = (rect.y + .1f) / texels.height;
    u1 = (rect.x + width + .2f) / texels.width; v1 = (rect.y + height + .2f) / texels.height;
    texture = gos_GetUiTextureId(handle);
    return texture != 0;
}

bool ForceGroupIcon::getUnitIconTexUV(uint64_t& texture, float& u0, float& v0, float& u1, float& v1) const
{
    return damageTexUV(damageIconIndex, unitIconX, unitIconY, texture, u0, v0, u1, v1);
}

unsigned long ForceGroupIcon::getUnitIconTexture() const
{
    return unit_icons::damageTexture(damageIconIndex);
}

bool ForceGroupIcon::getUnitIconBackTexUV(uint64_t& texture, float& u0, float& v0, float& u1, float& v1) const
{
    return damageTexUV(backDamageIndex, unitIconX, unitIconY, texture, u0, v0, u1, v1);
}

bool ForceGroupIcon::getPilotIconTexUV( uint64_t& glTex, float& u0, float& v0, float& u1, float& v1 ) const
{
	return pilotIcon.getTexUV( glTex, u0, v0, u1, v1 );
}

// INFO-IMGUI-SLICE-2: mirrors PilotIcon::render's UV math (note: the legacy
// code divides BOTH u and v by s_pilotTextureWidth — the pilot atlas is square;
// mirrored verbatim for pixel parity).
bool PilotIcon::getTexUV( uint64_t& glTex, float& u0, float& v0, float& u1, float& v1 ) const
{
	unsigned long single = 0;
	if ( !unit_icons::pilotPortraitUV( portraitKey, single, u0, v0, u1, v1 ) || single == 0 || single == 0xffffffff )
		return false;
	glTex = gos_GetUiTextureId( static_cast<DWORD>(single) );
	return glTex != 0;
}


bool VehicleIcon::init( Mover* pMover )
{
    setIconVariables();
    pilotIcon.setPortrait("_helmet");
    if (!pMover) return false;
    const auto& rect = unit_icons::damageRect(damageIconIndex);
    const auto textureHandle = unit_icons::damageTexture(damageIconIndex);
    TEXTUREPTR textureData = lockIconPage(textureHandle);
    if (!textureData.pTexture) return false;
    DWORD* dest = textureData.pTexture + rect.y * textureData.Width + rect.x;
    unit_icons::Icon source;
    if (!mechicon_package_hud::blit(pMover, unitIconX, unitIconY, false, dest, textureData.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY)))
        unit_icons::blit(hudSheet(true), pMover->getIconPictureIndex(), false, reinterpret_cast<uint32_t*>(dest),
                     textureData.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY), iconAppearanceName(pMover), &source);
    partMaps()[damageIconIndex] = unit_icon_map::build(reinterpret_cast<const uint32_t*>(dest), textureData.Width, static_cast<int>(unitIconX), static_cast<int>(unitIconY), mapColors(damageColors), sourceView(source));
    gos_UnLockTexture(textureHandle);
	unit = pMover;


	for ( int i = 0; i < 5; ++i )
	{
		bmpLocation[locationIndex][i].argb = 0xffffffff;
		bmpLocation[locationIndex][i].frgb = 0;
		bmpLocation[locationIndex][i].rhw = .5;
		bmpLocation[locationIndex][i].u = 0.;
		bmpLocation[locationIndex][i].v = 0.;
		bmpLocation[locationIndex][i].z = 0.;
	}

	memset( damage, 0, 5 );

	return true;

}

void VehicleIcon::update()
{
	char newDamage[5];

	memset( newDamage, 0, 5 );

	// do check against armor location
	ArmorLocation armor = unit->armor[GROUNDVEHICLE_LOCATION_FRONT];
	float tmp = armor.curArmor/static_cast<float>(armor.maxArmor);
	
	if ( tmp < .1 )
		newDamage[0] = 3;
	else if ( tmp < .3 )
		newDamage[0] = 2;
	else if ( tmp < .6 )
		newDamage[0] = 1;

	tmp = unit->armor[GROUNDVEHICLE_LOCATION_REAR].curArmor/static_cast<float>(unit->armor[GROUNDVEHICLE_LOCATION_REAR].maxArmor);
	if ( tmp < .1 )
		newDamage[1] = 3;
	else if ( tmp < .3 )
		newDamage[1] = 2;
	else if ( tmp < .6 )
		newDamage[1] = 1;

	tmp = unit->armor[GROUNDVEHICLE_LOCATION_LEFT].curArmor/static_cast<float>(unit->armor[GROUNDVEHICLE_LOCATION_LEFT].maxArmor);
		
	if ( tmp < .1 )
		newDamage[2] = 3;
	else if ( tmp < .3 )
		newDamage[2] = 2;
	else if ( tmp < .6 )
		newDamage[2] = 1;


	tmp = unit->armor[GROUNDVEHICLE_LOCATION_RIGHT].curArmor/static_cast<float>(unit->armor[GROUNDVEHICLE_LOCATION_RIGHT].maxArmor);

	if ( tmp < .1 )
		newDamage[3] = 3;
	else if ( tmp < .3 )
		newDamage[3] = 2;
	else if ( tmp < .6 )
		newDamage[3] = 1;

	armor = unit->armor[GROUNDVEHICLE_LOCATION_TURRET];
	tmp = armor.curArmor/static_cast<float>(armor.maxArmor);
	if ( tmp < .1 )
		newDamage[4] = 3;
	else if ( tmp < .3 )
		newDamage[4] = 2;
	else if ( tmp < .6 )
		newDamage[4] = 1;


	for ( int i = 0; i < 5; ++i )
	{
		if ( newDamage[i] != damage[i] )
		{	
            const auto& rect = unit_icons::damageRect(damageIconIndex);
            const auto textureHandle = unit_icons::damageTexture(damageIconIndex);
            TEXTUREPTR textureData = lockIconPage(textureHandle);
            if (!textureData.pTexture) continue;
            paintDamagePart( damageIconIndex, textureData.pTexture + rect.y * textureData.Width + rect.x, textureData.Width, i, newDamage, 0, 4, damageColors );

			gos_UnLockTexture(textureHandle);
		}
		damage[i] = newDamage[i];
	}
}

// Six pilot health pips in one row directly above the portrait, as wide as the portrait (owner mockup 12-07): the strip between
// the name bar and the portrait frame, on the mech bar's rows, so the mech bar at the left and the pips never overlap. The mech
// bar mixes armour, weapons and pilot wounds into one length (BattleMech::getTotalEffectiveness), so these are the pilot alone.
// A lost point leaves a dim pip, so the count of six stays readable. Every pip is the same fill rect, so spacing is even.
int g_pilotPipVariant = mc2::feedback::kPilotPipVariant;   // `pipvariant N` dev verb
float g_pilotPipWoundsOverride = -1.0f;                    // `pipwounds N` dev verb: every card shows N wounds

void ForceGroupIcon::drawPilotPips( float pilotWounds, float healthFraction )
{
	namespace fb = mc2::feedback;
	const bool pips = pilotWounds >= 0.0f && mc2::options::current().pilotHealthBar;
	if ( pips && g_pilotPipWoundsOverride >= 0.0f )
		pilotWounds = g_pilotPipWoundsOverride;

	// One roster strip between the name bar and the portrait frame: the mech bar (left) and the pips (right) share one row; the
	// flush lays both out in whole device pixels (RenderCore/HudSegmentLayout.h). The quad spans the card's inner frame x the strip;
	// the fractions place the mech-icon column, the divider (portrait frame left edge) and the portrait's right edge in it.
	const float cl = static_cast<float>( selectionRect[locationIndex].left + 1 );
	const float cr = static_cast<float>( selectionRect[locationIndex].right );
	const float top = static_cast<float>( textArea[locationIndex].bottom );
	const float bottom = static_cast<float>( pilotRect[locationIndex].top );
	const float w = cr - cl, h = bottom - top;
	if ( !( w > 0.0f ) || !( h > 0.0f ) )
		return;
	const int lit = pips ? fb::pilotPipsLit( pilotWounds ) : 0;
	const int variant = g_pilotPipVariant;
	const bool backed = variant >= 2;
	gos_VERTEX v[4];
	memset( v, 0, sizeof( v ) );
	v[0].rhw = v[1].rhw = v[2].rhw = v[3].rhw = 1.0f;
	v[0].x = v[1].x = cl;
	v[2].x = v[3].x = cr;
	v[0].y = v[3].y = top;
	v[1].y = v[2].y = bottom;
	gos_SetRenderState( gos_State_Texture, 0 );
	gos_SetRenderState( gos_State_ZWrite, 0 );
	gos_SetRenderState( gos_State_ZCompare, 0 );
	gos_SetRenderState( gos_State_AlphaMode, gos_Alpha_AlphaInvAlpha );
	gos_SetHudSegmentBar( pips ? fb::kPilotPips : 0, lit, fb::pilotPipColour( lit ), backed ? fb::kPipEmptySolid : fb::kPipEmpty, fb::kPipBacking, variant );
	gos_SetHudRosterStrip( locationIndex + 1, ( bmpLocation[locationIndex][0].x - cl ) / w, ( pilotRect[locationIndex].left - cl ) / w,
	                       ( pilotRect[locationIndex].right - cl ) / w, ( textArea[locationIndex].top - top ) / h, healthFraction,
	                       SB_GREEN, SB_GREEN & 0x7f7f7f, variant == 0 ? -1 : 0 );
	gos_DrawQuads( v, 4 );
}

int ForceGroupIcon::sort( const void* p1, const void* p2 )
{
	ForceGroupIcon* m1 = *static_cast<ForceGroupIcon**>(const_cast<void*>(p1));
	ForceGroupIcon* m2 = *static_cast<ForceGroupIcon**>(const_cast<void*>(p2));

	bool bv1 = dynamic_cast<VehicleIcon*>(m1) ? 1 : 0;
	bool bv2 = dynamic_cast<VehicleIcon*>(m2) ? 1 : 0;


	for ( int i = 1; i < 10; ++i )
	{
		bool bM1 =  m1->unit->isInUnitGroup( i == 10 ? 0 : i );
		bool bM2 =  m2->unit->isInUnitGroup( i == 10 ? 0 : i );

		if ( bM1 && !bM2 )
			return -1;
		if ( bM2 && !bM1 )
			return 1;
		if ( bM2 && bM1 ) // if same force group, use weight
		{
			break;
		}
	}

	if ( bv2 && !bv1 )
		return -1;
	else if ( bv1 && !bv2 )
		return 1;
	

	int w1 = m1->unit->getTonnage();
	int w2 = m2->unit->getTonnage();

	if ( w1 < w2  )
		return -1;
	else if ( w2 < w1)
		return 1;

	// OK these are exactly the same, compare pilot names
	int retVal = ( strcmp( m1->getPilotName(), m2->getPilotName() ) );

	if ( retVal == 0 )
		return m1 < m2;

	return retVal;
}

const char* ForceGroupIcon::getPilotName()
{
	return unit->getPilot()->getName();
}

void ForceGroupIcon::setLocationIndex( int i )
{ 
	locationIndex = i; 
}

// Draw only: reads deathAnimationTime. The deselection, the clock and the group removal live in
// updateDeathAnimation (ForceGroupBar::update, quiescent frame part); the draw overlaps the sim worker.
void ForceGroupIcon::drawDeathEffect()
{
	bool bFinished = true;
    int i = 0;
	for (; i < NUM_DEATH_INFOS - 1; i++ )
	{
		if ( animationInfos[i].time < deathAnimationTime &&
			 animationInfos[i+1].time > deathAnimationTime )
		{
			float totalTime = animationInfos[i+1].time - animationInfos[i].time;
			float currentTime = deathAnimationTime - animationInfos[i].time;

			float percent = currentTime/totalTime;
			
			// since I know we're going from white to black, I'm only going to much with the alpha separately
			uint32_t alphaMin = (animationInfos[i].color >> 24) & 0xff;
			uint32_t alphaMax = (animationInfos[i+1].color >> 24)& 0xff;

			uint32_t newAlpha = static_cast<float>(alphaMin) + (static_cast<float>((alphaMax - alphaMin)))*percent;
			
			uint32_t redMin = (animationInfos[i].color & 0x00ff0000)>>16;
			uint32_t redMax = (animationInfos[i+1].color & 0x00ff0000)>>16;
			uint32_t newRed = static_cast<float>(redMin) + (static_cast<float>((redMax - redMin)))*percent;
			
			uint32_t greenMin = (animationInfos[i].color & 0x0000ff00)>>8;
			uint32_t greenMax = (animationInfos[i+1].color & 0x0000ff00)>>8;
			uint32_t newGreen = static_cast<float>(greenMin) + (static_cast<float>((greenMax - greenMin)))*percent;
			
			uint32_t blueMin = animationInfos[i].color & 0x000000ff;
			uint32_t blueMax = animationInfos[i+1].color & 0x000000ff;
			uint32_t newBlue = static_cast<float>(blueMin) + (static_cast<float>((blueMax - blueMin)))*percent;

			uint32_t newColor = newBlue + (newGreen << 8) + (newRed << 16) + (newAlpha <<24);
							
			drawRect( selectionRect[locationIndex], newColor );
			bFinished = false;

			if ( i == 0 )
			{
				long color = 0xff000000;
				if ( deathAnimationTime < .4 
					|| (deathAnimationTime > .8 && deathAnimationTime < 1.2)
					|| (deathAnimationTime > 1.6 && deathAnimationTime < 2.0))
				{
					color = 0xffff0000;
				}
				drawEmptyRect( selectionRect[locationIndex], color, color );
			}
		}
	}

	if ( bFinished )
	{
		drawRect( selectionRect[locationIndex], animationInfos[i].color );
	}
}

// Main, frame part (ForceGroupBar::update, before extract and the kick): the sim-side half of the death
// animation. Same order as the old draw: the frame that begins the animation adds no time, each later frame
// adds frameLength, and the group removal runs once, on the frame the icon is deleted.
void ForceGroupIcon::updateDeathAnimation()
{
	if ( !deathAnimationTime )
		beginDeathAnimation();
	else
		deathAnimationTime += frameLength;
	unit->setSelected( 0 );
	if ( deathAnimationOver() )
	{
		unit->addToUnitGroup( -1 );
		//------------------------------------------------------------
		// This tells all machines to drop this mover from the team...
		if (MPlayer)
			MPlayer->sendReinforcement(0, unit->netRosterIndex, "noname", 0, unit->getPosition(), 7);
	}
}

void ForceGroupIcon::setIconVariables()
{
	switch( Environment.screenWidth )
	{

	}

	curScreenWidth = Environment.screenWidth;

    // The canvas controls pilot/layout dimensions; unit art retains native detail.
    const auto source = unit_icons::hudIconSource(Environment.drawableWidth, Environment.screenWidth);
    unitIconX = source.width;
    unitIconY = source.height;
}

PilotIcon::PilotIcon() = default;

void PilotIcon::render( float left, float top, float right, float bottom ) 
{
	gos_VERTEX pilotLocation[5];
	for (auto & pilotLocationElem : pilotLocation)
	{
		pilotLocationElem.argb = 0xffffffff;
		pilotLocationElem.rhw = .5;
		pilotLocationElem.frgb = 0;
		pilotLocationElem.z = 0;
	}
	pilotLocation[0].x = pilotLocation[1].x = left;
	pilotLocation[3].x = pilotLocation[2].x = right;
	pilotLocation[0].y = pilotLocation[3].y = top;
	pilotLocation[1].y = pilotLocation[2].y = bottom;
	pilotLocation[4] = pilotLocation[0];

	unsigned long single = 0;
	float su0 = 0, sv0 = 0, su1 = 0, sv1 = 0;
	if ( !unit_icons::pilotPortraitUV( portraitKey, single, su0, sv0, su1, sv1 ) )
		return;
	pilotLocation[0].u = pilotLocation[1].u = su0;
	pilotLocation[3].u = pilotLocation[2].u = su1;
	pilotLocation[0].v = pilotLocation[3].v = sv0;
	pilotLocation[1].v = pilotLocation[2].v = sv1;
	const int gosID = static_cast<int>(single);
	pilotLocation[4] = pilotLocation[0];

	gos_SetRenderState( gos_State_Texture, gosID );
	// here I need to draw the pilot icon
	gos_DrawTriangles( pilotLocation, 3 );
	gos_DrawTriangles( &pilotLocation[2], 3 );

}

void PilotIcon::setPilot( MechWarrior* pWarrior )
{
	if ( pWarrior )
		portraitKey = pWarrior->getPortraitKey();
}

//*************************************************************************************************
// end of file ( MechIcon.cpp )
