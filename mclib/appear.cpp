//---------------------------------------------------------------------------
//
// Appear.cpp -- File contains the Basic Game Appearance operator overrides
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//---------------------------------------------------------------------------
// Include Files
#ifndef APPEAR_H
#include"appear.h"
#endif

#ifndef CAMERA_H
#include"camera.h"
#endif

#ifndef APPRTYPE_H
#include"apprtype.h"
#endif

#ifndef DBASEGUI_H
#include"dbasegui.h"
#endif

#ifndef CELINE_H
#include"celine.h"
#endif

#ifndef CEVFX_H
#include"cevfx.h"
#endif

//#ifndef FONT_H
//#include"font.h"
//#endif

#include <algorithm>
#include <gameos.hpp>
#include "gos_visual_capture.h"       // VISUAL-CAPTURE-CLEAN-1
#include "access_hud.h"               // ACCESS-08 thick selection, health bar size
#include "Gates/render_options.h"
#include "gos_postprocess.h"   // VK-GL-LOST-DRAWS tags

extern bool useFog;

// VK-FIELD-SELECT-1 ──────────────────────────────────────────────────────────
// Under the VK shared-GBuffer umbrella the native VK composite is the SOLE
// present-image producer and samples only the shared scene color0 — GL scene
// draws into the discarded GL backbuffer VANISH (the all-or-nothing invariant,
// VK-ARC-STATE.md). The world-space unit SELECTION BRACKETS and over-unit HEALTH
// BARS are screen-space gos immediate draws (LineElement -> gos_DrawLines,
// PolygonQuadElement -> gos_DrawTriangles) issued with gos_State_IsHUD OFF, so
// they land in that discarded backbuffer and disappear (while the force-group
// HUD-panel bars, which ride the IsHUD queue, survive — the reported asymmetry).
//
// Fix: while the umbrella is armed, route these draws through gos_State_IsHUD so
// they buffer into the HUD tail queue that the VK present tail renders
// (kHudLineBatch + kHudTriBatch are represented by vkHudDrawRepresentable). The
// vertices are already SCREEN-SPACE (upperLeft/lowerRight are projected, clamped
// to getScreenResX/Y), so the HUD tail's screen->NDC map is exact. scaleExempt so
// the bottom-band HUD-shrink transform in flushHUDBatch does not detach the
// decoration from its unit. Umbrella OFF -> IsHUD untouched -> byte-identical GL.
namespace {
struct VkHudRouteScope {
    bool prevExempt;
    VkHudRouteScope() : prevExempt(gos_GetHudScaleExempt()) {
        gos_SetHudScaleExempt(true);
        gos_SetRenderState(gos_State_IsHUD, 1);
    }
    ~VkHudRouteScope() {
        gos_SetRenderState(gos_State_IsHUD, 0);
        gos_SetHudScaleExempt(prevExempt);
    }
};
} // namespace

//---------------------------------------------------------------------------
// class Appearance
//---------------------------------------------------------------------------
void Appearance::drawTextHelp (char *text, unsigned long color)
{
	drawTextHelpFrom(text, color, captureOverlay());
}

void Appearance::drawTextHelpFrom (char *text, unsigned long color, const OverlayRecord& o)
{
	DWORD width, height;
	Stuff::Vector4D moveHere;
	moveHere = o.screenPos;


	gos_TextSetAttributes (gosFontHandle, 0, gosFontScale, false, true, false, false);
	gos_TextStringLength(&width,&height,text);

	moveHere.y = o.lowerRight.y + 10.0f;
	moveHere.x -= width / 2;
	moveHere.z = width;
	moveHere.w = height;

	globalFloatHelp->setFloatHelp(text,moveHere,color,SD_BLACK,1.0f,true,false,false,false);
}

void Appearance::drawTextHelp( char* text )
{
	drawTextHelp( text, SD_GREEN );
}
void Appearance::drawPilotName(char *text, unsigned long color )
{
	DWORD width, height;
	Stuff::Vector4D moveHere;
	moveHere = screenPos;


	gos_TextSetAttributes (gosFontHandle, 0, gosFontScale, false, true, false, false);
	gos_TextStringLength(&width,&height,text);

	moveHere.y = lowerRight.y + 10.0f + height;
	moveHere.x -= width / 2;
	moveHere.z = width;
	moveHere.w = height;

	globalFloatHelp->setFloatHelp(text,moveHere,color,SD_BLACK,1.0f,true,false,false,false);
}

//---------------------------------------------------------------------------
void Appearance::drawSelectBox (DWORD color)
{
	Stuff::Vector4D				ul, br, pos1, pos2;
	float						offsets;

	AppearanceType *appearType = getAppearanceType();
	if (appearType && appearType->typeBoundExists())
	{		   
		// [PROJECTZ:ScreenXYOracle id=appear_select_box_ul]
		eye->projectForScreenXY(appearType->typeUpperLeft,ul);
		ul.z = HUD_DEPTH;
		
		// [PROJECTZ:ScreenXYOracle id=appear_select_box_lr]
		eye->projectForScreenXY(appearType->typeLowerRight,br);
		br.z = HUD_DEPTH;
	}
	else
	{
		ul.x = upperLeft.x;
		ul.y = upperLeft.y;
		ul.z = HUD_DEPTH;

		br.x = lowerRight.x;
		br.y = lowerRight.y;
		br.z = HUD_DEPTH;
	}

	//-----------------------------------------------------
	// Must scale the magic numbers for select bracket
	offsets = 5.0f * eye->getScaleFactor();

	pos1.x = (ul.x-offsets);
	pos1.y = (ul.y-offsets);
	pos1.z = ul.z;

	pos2.x = (ul.x-offsets);
	pos2.y = static_cast<float>(ul.y);
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = (ul.x-offsets);
	pos1.y = (ul.y-offsets);
	pos1.z = ul.z;

	pos2.x = static_cast<float>(ul.x);
	pos2.y = (ul.y-offsets);
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = (br.x+offsets);
	pos1.y = (ul.y-offsets);
	pos1.z = ul.z;

	pos2.x = (br.x+offsets);
	pos2.y = static_cast<float>(ul.y);
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = (br.x+offsets);
	pos1.y = (ul.y-offsets);
	pos1.z = ul.z;

	pos2.x = static_cast<float>(br.x);
	pos2.y = (ul.y-offsets);
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = (br.x+offsets);
	pos1.y = (br.y+offsets);
	pos1.z = ul.z;

	pos2.x = (br.x+offsets);
	pos2.y = static_cast<float>(br.y);
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = (br.x+offsets);
	pos1.y = (br.y+offsets);
	pos1.z = ul.z;

	pos2.x = static_cast<float>(br.x);
	pos2.y = (br.y+offsets);
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = (ul.x-offsets);
	pos1.y = (br.y+offsets);
	pos1.z = ul.z;

	pos2.x = (ul.x-offsets);
	pos2.y = static_cast<float>(br.y);
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = (ul.x-offsets);
	pos1.y = (br.y+offsets);
	pos1.z = ul.z;

	pos2.x = static_cast<float>(ul.x);
	pos2.y = (br.y+offsets);
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
}
	
//---------------------------------------------------------------------------
// One set of eight bracket lines around upperLeft/lowerRight, grown outward by `grow` pixels, arms armScale x the stock length.
static void drawBracketSet (const Stuff::Vector4D& upperLeft, const Stuff::Vector4D& lowerRight, DWORD color, float grow, float armScale);

void Appearance::drawSelectBrackets (DWORD color)
{
	drawSelectBracketsFrom(color, captureOverlay());
}

void Appearance::drawSelectBracketsFrom (DWORD color, const OverlayRecord& o)
{
	if (gos::visual_capture::cleanFrame()) return;   // VISUAL-CAPTURE-CLEAN-1
	VkHudRouteScope			_hudRoute;   // VK-FIELD-SELECT-1: survive the VK umbrella
	// ACCESS-08 Thick selection: three nested sets one pixel apart, longer arms. Off = one set, grow 0, arms 1.0: the stock lines.
	const bool thick = mc2::options::current().thickSelection;
	const int passes = mc2::access::selectionPasses(thick);
	for (int pass = 0; pass < passes; ++pass)
		drawBracketSet(o.upperLeft, o.lowerRight, color, static_cast<float>(pass), mc2::access::selectionArmScale(thick));
}

static void drawBracketSet (const Stuff::Vector4D& upperLeft, const Stuff::Vector4D& lowerRight, DWORD color, float grow, float armScale)
{
	float					offsets = 5.0 * eye->getScaleFactor() * armScale;
	Stuff::Vector4D			pos1;
	Stuff::Vector4D			pos2;
	Stuff::Vector4D			ul, br;

<<<<<<< HEAD
	ul.x = o.upperLeft.x;
	ul.y = o.upperLeft.y;
	ul.z = HUD_DEPTH;

	br.x = o.lowerRight.x;
	br.y = o.lowerRight.y;
=======
	ul.x = upperLeft.x - grow;
	ul.y = upperLeft.y - grow;
	ul.z = HUD_DEPTH;

	br.x = lowerRight.x + grow;
	br.y = lowerRight.y + grow;
>>>>>>> 8fa50283a5 (draft(ACCESS-08): high-contrast cursor, thick selection, health bar size)
	br.z = HUD_DEPTH;

	pos1.x = ul.x;
	pos1.y = ul.y;
	pos1.z = ul.z;

	pos2.x = ul.x+offsets;
	pos2.y = ul.y;
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}

	pos1.x = ul.x;
	pos1.y = ul.y;
	pos1.z = ul.z;

	pos2.x = ul.x;
	pos2.y = ul.y+offsets;
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = br.x;
	pos1.y = ul.y;
	pos1.z = ul.z;

	pos2.x = br.x;
	pos2.y = ul.y+offsets;
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = br.x;
	pos1.y = ul.y;
	pos1.z = ul.z;

	pos2.x = br.x-offsets;
	pos2.y = ul.y;
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}

	pos1.x = ul.x;
	pos1.y = br.y;
	pos1.z = br.z;

	pos2.x = ul.x;
	pos2.y = br.y-offsets;
	pos2.z = br.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	pos1.x = ul.x;
	pos1.y = br.y;
	pos1.z = br.z;

	pos2.x = ul.x+offsets;
	pos2.y = br.y;
	pos2.z = br.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
	
 	pos1.x = br.x;
	pos1.y = br.y;
	pos1.z = br.z;

	pos2.x = br.x;
	pos2.y = br.y-offsets;
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
	
 	pos1.x = br.x;
	pos1.y = br.y;
	pos1.z = br.z;

	pos2.x = br.x-offsets;
	pos2.y = br.y;
	pos2.z = ul.z;
	pos2.w = pos1.w = 1.0f;
	
	{
		LineElement newElement(pos1,pos2,color,nullptr,-1);
		newElement.draw();
	}
}
	
//-----------------------------------------------------------------------------
void DrawBox(float l, float t, float r, float b)
{
	Stuff::Vector4D		p1, p2;

	p1.x = l;
	p1.y = t;
	p1.z = HUD_DEPTH;
	p1.w = 1.0;

	p2.x = r;
	p2.y = t;
	p2.z = HUD_DEPTH;
	p2.w = 1.0;

	{
		LineElement newElement(p1,p2,SD_BLACK,nullptr,-1);
		newElement.draw();
	}

	p1.x = r;
	p1.y = t;

	p2.x = r;
	p2.y = b;

	{
		LineElement newElement(p1,p2,SD_BLACK,nullptr,-1);
		newElement.draw();
	}

	p1.x = r;
	p1.y = b;

	p2.x = l;
	p2.y = b;

	{
		LineElement newElement(p1,p2,SD_BLACK,nullptr,-1);
		newElement.draw();
	}

	p1.x = l;
	p1.y = t;

	p2.x = l;
	p2.y = b;

	{
		LineElement newElement(p1,p2,SD_BLACK,nullptr,-1);
		newElement.draw();
	}
}

void Appearance::drawIcon( unsigned long bmpHandle, unsigned long bmpWidth,
						  unsigned long bmpHeight, unsigned long color, 
						  unsigned long where )
{
	// ignoring where for now
	float			offset = 8.0 * eye->getScaleFactor();
	float			trueHeight = HEIGHT * eye->getScaleFactor();
	float			Y = upperLeft.y - offset - trueHeight -  2 * bmpHeight;
	float			X = (upperLeft.x + lowerRight.x)/2.f - bmpWidth/2.f;

	gos_VERTEX v[4]; 

	for (auto & i : v)
	{
		i.argb = color;
		i.frgb = 0;
		i.z = 0.f;
		i.rhw = .5f;
		i.x = X;
		i.y = Y;
		i.u = .25; // might want to pass these in too....
		i.v = 0.f;
	}

	v[2].x = v[3].x = X + bmpWidth;
	v[1].y = v[2].y = Y + bmpHeight;
	v[2].u = v[3].u = 9.f/16.f;
	v[1].v = v[2].v = 5.f/16.f;

	gos_VERTEX v1[3];
	v1[0] = v[0];
	v1[1] = v[2];
	v1[2] = v[3];
	mc2::renderSubmissions().addVertices(bmpHandle,v,MC2_ISHUDLMNT);
	mc2::renderSubmissions().addVertices(bmpHandle,v1,MC2_ISHUDLMNT);
}
	
//---------------------------------------------------------------------------
void Appearance::drawBars (void)
{
	// The live-member overlay (movers): the member clamp the old body made before drawing, kept for them; the clamp is also in the copy.
	if (!gos::visual_capture::cleanFrame()) barStatus = std::min(barStatus, 1.0f);
	drawBarsFrom(captureOverlay());
}

void Appearance::drawBarsFrom (const OverlayRecord& o)
{
	if (gos::visual_capture::cleanFrame()) return;   // VISUAL-CAPTURE-CLEAN-1
	VkHudRouteScope	_hudRoute;   // VK-FIELD-SELECT-1: survive the VK umbrella
	//-----------------------------------------
	// Change to GOS DrawQuad code for HWare!!
	float			offset = 8.0 * eye->getScaleFactor();		//Remember, EVEN numbers!!!
<<<<<<< HEAD
	float			trueWidth = WIDTH * eye->getScaleFactor() * 2;
	float			trueHeight = HEIGHT * eye->getScaleFactor();
	float			topY = o.upperLeft.y - offset - trueHeight;
	float			leftX = floor((o.upperLeft.x + o.lowerRight.x)/2.f - trueWidth / 2);
=======
	const float		barScale = mc2::access::healthBarScale(mc2::options::current().healthBarSize);   // ACCESS-08, 1.0 = stock
	float			trueWidth = WIDTH * eye->getScaleFactor() * 2 * barScale;
	float			trueHeight = HEIGHT * eye->getScaleFactor() * barScale;
	float			topY = upperLeft.y - offset - trueHeight;
	float			leftX = floor((upperLeft.x + lowerRight.x)/2.f - trueWidth / 2);
>>>>>>> 8fa50283a5 (draft(ACCESS-08): high-contrast cursor, thick selection, health bar size)
	
	DWORD					color;
	
	if (!o.barColor)
	{
		if (o.barStatus >= 0.5)
			color = SB_GREEN;
		else if (o.barStatus > 0.2)
			color = SB_YELLOW;
		else if ( o.barStatus )
			color = SB_RED;
		else
			color = 0;
	}
	else
		color = o.barColor;
		
	float barLength = trueWidth * o.barStatus;

	gos_VERTEX vertices[4];
	
	vertices[0].x 		= leftX - 1.0;
	vertices[0].y 		= topY - 1.0;
	vertices[0].z		= HUD_DEPTH;
	vertices[0].rhw		= 0.5;
	vertices[0].u		= 0.0;
	vertices[0].v		= 0.0;
	vertices[0].argb	= color | 0xff000000;	  //Factor out the alpha color!!
	vertices[0].frgb	= 0x00000000; 
	
	vertices[1].x 		= leftX + barLength + 1.0;
	vertices[1].y 		= topY - 1.0;
	vertices[1].z		= HUD_DEPTH;
	vertices[1].rhw		= 0.5;
	vertices[1].u		= 0.0;
	vertices[1].v		= 0.0;
	vertices[1].argb	= color | 0xff000000;     //Factor out the alpha color!! 
	vertices[1].frgb	= 0x00000000; 
	
	vertices[2].x 		= leftX + barLength + 1.0;
	vertices[2].y 		= topY + trueHeight + 1.0;
	vertices[2].z		= HUD_DEPTH;
	vertices[2].rhw		= 0.5;
	vertices[2].u		= 0.0;
	vertices[2].v		= 0.0;
	vertices[2].argb	= color | 0xff000000;     //Factor out the alpha color!! 
	vertices[2].frgb	= 0x00000000; 
	
	vertices[3].x 		= leftX - 1.0;
	vertices[3].y 		= topY + trueHeight + 1.0;
	vertices[3].z		= HUD_DEPTH;
	vertices[3].rhw		= 0.5;
	vertices[3].u		= 0.0;
	vertices[3].v		= 0.0;
	vertices[3].argb	= color | 0xff000000;     //Factor out the alpha color!! 
	vertices[3].frgb	= 0x00000000; 
		
	PolygonQuadElement newElement;
	newElement.init(vertices);

	gos_SetRenderState( gos_State_Fog, 0);

	newElement.draw();
	
	DrawBox(vertices[0].x,vertices[0].y,(leftX + trueWidth + 1.0),vertices[2].y);

	DWORD fogColor = eye->currentLighting().fogColor;

	//-----------------------------------------------------
	// FOG time.  Set Render state to FOG on!
	if (useFog)
	{
		gos_SetRenderState( gos_State_Fog, fogColor);
	}
}

//---------------------------------------------------------------------------
