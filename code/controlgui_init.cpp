#include "../RenderCore/TextureService.h"
#include "mod_limits.h"
// ControlGui: button, static and rect initialisation from the .fit files and resolution swap.
// Declared in the class headers; shared names in controlgui_internal.h.
#include "controlgui_internal.h"
#include "../mclib/texture_assets.h"
#include "objectives_panel.h"
#include "mc2fmt.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include <algorithm>
#include <iterator>
#include <cmath>
#include "campaign_hud.h"
#include "hudimguipanel.h"
#include "../GameOS/gameos/hud_mask.h"
#include "../GameOS/gameos/gos_visual_capture.h"
#include "../GameOS/gameos/tune_mode_state.h"
#include "../Gates/own/MC2_HUD_SKIP.h"


namespace {
// Layouts can come from mods. Keep the slots indexed directly by the HUD even
// when a count is missing, and don't turn a bad count into thousands of seeks.
long layoutCount(FitIniFile& file, const char* key, long required = 0) {
    long count = 0;
    const bool readOk = file.readIdLong(key, count) == NO_ERR;
    if (!mc2::limits::layoutCountValid(readOk, count, required)) {
        mc2::fmt::print_err("[LAYOUT_COUNT] invalid {} in {}, using {}\n", key, mc2::fmt::safe(file.getFilename()), required);
        return required;
    }
    return count;
}

void makeObjectiveMarkerTransparent(StaticInfo& tile) {
    const auto image = mc2::textures::image(tile.textureHandle);
    if (!image || image->vkFormat != 37 || image->width != image->height)
        return;
    std::vector<DWORD> pixels(static_cast<size_t>(image->width) * image->height);
    if (image->pixels.size() != pixels.size() * sizeof(DWORD))
        return;
    memcpy(pixels.data(), image->pixels.data(), image->pixels.size());
    auto* rgba = reinterpret_cast<uint8_t*>(pixels.data());
    for (size_t i = 0; i < pixels.size(); ++i)
        mc2::objectives_panel::clearMarkerBackground(rgba + i * 4);
    const DWORD replacement = mc2::textures::fromRawPixels(
        pixels.data(), gos_Texture_Alpha, 0, image->width);
    if (!replacement || replacement >= mc2::textures::kTextureAssetLimit)
        return;
    mc2::textures::release(tile.textureHandle);
    tile.textureHandle = replacement;
}
}

void ControlButton::initButtons( FitIniFile& buttonFile, long buttonCount, ControlButton* Buttons, ButtonData* Data, const char* str, aFont* font )
{
	ZoneScopedN("ControlButton::initButtons");
	char path[256];
	for ( int i = 0; i < buttonCount; ++i )
	{
		ZoneScopedN("ControlButton::initButtons button");
		mc2::fmt::to_buf(path, "{}{:d}", mc2::fmt::safe(str), mc2::fmt::as_i32(i));
		Buttons[i] = {};
		Buttons[i].ID = -1;
		Buttons[i].state = HIDDEN;
		Buttons[i].data = &Data[i];
		Data[i] = {};

		long result;
		{
			ZoneScopedN("ControlButton::initButtons seekBlock");
			result = buttonFile.seekBlock( path );
		}
		if ( result != NO_ERR )
		{
			mc2::fmt::print_err("[LAYOUT_BUTTON] file={} missing block={}\n",
				mc2::fmt::safe(buttonFile.getFilename()), path);
			continue;
		}

		{
			ZoneScopedN("ControlButton::initButtons metadata");
			buttonFile.readIdLong( "ID", Buttons[i].ID );
			buttonFile.readIdString("FileName", Data[i].fileName, 32 );

			buttonFile.readIdLong( "HelpCaption", Data[i].helpTextHeader );
			buttonFile.readIdLong( "HelpDesc", Data[i].helpTextID );
			buttonFile.readIdLong( "TextID", Data[i].textID );
			buttonFile.readIdLong( "TextNormal", Data[i].textColors[0] );
			buttonFile.readIdLong( "TextPressed", Data[i].textColors[1] );
			buttonFile.readIdLong( "TextDisabled", Data[i].textColors[2] );
			buttonFile.readIdLong( "TextHighlight", Data[i].textColors[3] );
		}
		if ( font )
			Data[i].textFont = *font;

		long x, y, width, height;

		{
			ZoneScopedN("ControlButton::initButtons layout");
			buttonFile.readIdLong( "XLocation", x );
			buttonFile.readIdLong( "YLocation", y );
			
			x += ControlGui::hiResOffsetX;
			y += ControlGui::hiResOffsetY;
			
			buttonFile.readIdLong( "Width", width );
			buttonFile.readIdLong( "Height", height );

			buttonFile.readIdLong( "HelpCaption", Data[i].helpTextHeader );
			buttonFile.readIdLong( "HelpDesc", Data[i].helpTextID );

			buttonFile.readIdBoolean( "texturesRotated", Data[i].textureRotated );
		}


		Buttons[i].data = &Data[i];

        // sebi: initialize state so it is not garbage
		Buttons[i].state = ENABLED;
		
		{
			ZoneScopedN("ControlButton::initButtons setupVertices");
		Buttons[i].location[0].x = Buttons[i].location[1].x = x;
		Buttons[i].location[0].y = Buttons[i].location[3].y = y;
		Buttons[i].location[2].x = Buttons[i].location[3].x = x + width;
		Buttons[i].location[1].y = Buttons[i].location[2].y = y + height;

		for (auto & locationElem : Buttons[i].location)
		{
			locationElem.argb = 0xffffffff;
			locationElem.frgb = 0;
			locationElem.rhw = .5;
			locationElem.u = 0.f;
			locationElem.v = 0.f;
			locationElem.z = 0.f;
		}
		}
			
		
		if ( 0 == Buttons[i].data->textureHandle )
		{
			ZoneScopedN("ControlGui::initButtons loadButtonTexture");
			char file[256];
			strcpy( file, artPath );
			strcat( file, Buttons[i].data->fileName );
			strcat( file, ".tga" );
			S_strlwr( file );
			int ID = mc2::textures::load( file, gos_Texture_Alpha, 0, 0, 0x2 );
			Buttons[i].data->textureHandle = ID;
			DWORD logicalWidth = 0;
			DWORD logicalHeight = 0;
			if ( mc2::textures::logicalSize( ID, logicalWidth, logicalHeight ) )
			{
				Buttons[i].data->fileWidth = logicalWidth;
				Buttons[i].data->fileHeight = logicalHeight;
			}
			else
			{
            const auto dims=RenderCore::textureService().dimensions(RenderCore::textureService().handleOfNode(ID));
            Buttons[i].data->fileWidth=dims.logicalWidth; Buttons[i].data->fileHeight=dims.logicalHeight;
		}
		}

		{
			ZoneScopedN("ControlButton::initButtons uvRead");
			if ( NO_ERR != buttonFile.readIdLong( "UNormal", Buttons[i].data->stateCoords[0][0] ) )
				Buttons[i].data->stateCoords[0][0] = -1.f;

			if ( NO_ERR != buttonFile.readIdLong( "VNormal", Buttons[i].data->stateCoords[0][1] ) )
				Buttons[i].data->stateCoords[0][1] = -1.f;


			if ( NO_ERR != buttonFile.readIdLong( "UPressed", Buttons[i].data->stateCoords[1][0] ) )
				Buttons[i].data->stateCoords[1][0] = -1.f;

			if ( NO_ERR != buttonFile.readIdLong( "VPressed", Buttons[i].data->stateCoords[1][1] ) )
				Buttons[i].data->stateCoords[1][1] = -1.f;

			if ( NO_ERR != buttonFile.readIdLong( "UDisabled", Buttons[i].data->stateCoords[2][0] ) )
				Buttons[i].data->stateCoords[2][0] = -1.f;

			if ( NO_ERR != buttonFile.readIdLong( "VDisabled", Buttons[i].data->stateCoords[2][1] ) )
				Buttons[i].data->stateCoords[2][1] = -1.f;

			if ( NO_ERR != buttonFile.readIdLong( "UAmbiguous", Buttons[i].data->stateCoords[3][0] ) )
			{
				if ( NO_ERR != buttonFile.readIdLong( "UHighlight", Buttons[i].data->stateCoords[3][0] ) )
					Buttons[i].data->stateCoords[3][0] = -1.f;
			}

			if ( NO_ERR != buttonFile.readIdLong( "VAmbiguous", Buttons[i].data->stateCoords[3][1] ) )
			{
				if ( NO_ERR != buttonFile.readIdLong( "VHighlight", Buttons[i].data->stateCoords[3][1] ) )
					Buttons[i].data->stateCoords[3][1] = -1.f;
			}

			buttonFile.readIdLong( "UWidth", Buttons[i].data->textureWidth );
			buttonFile.readIdLong( "VHeight", Buttons[i].data->textureHeight );
		}

		{
			ZoneScopedN("ControlButton::initButtons stateSetup");
		Buttons[i].disable( 0 );
		Buttons[i].press( 0 );
		}
	}

}

// Keep the original quads (including rotated UVs) instead of rasterizing a
// screen-sized image: nearest sampling and alpha blending remain unchanged.
void ControlGui::bakeFrame()
{
	ZoneScopedN("ControlGui::bakeFrame");
	frameAtlas.reset();
	frameVertices.clear();
	frameSplit = 0;
	const auto* dynamic = ForceGroupBar::s_coverIcon;
	frameScale = gos_GetHudScale();
	frameWidth = Environment.screenWidth;
	frameHeight = Environment.screenHeight;
	struct Source { unsigned long handle; std::shared_ptr<const RenderCore::KtxImage> image; };
	std::vector<Source> sources;
	uint32_t tile = 1;
	int band = -1;
	for (int i = 0; i < staticCount; ++i) {
		const auto& info = staticInfos[i];
		if (&info == dynamic || info.location[0].x == info.location[2].x ||
		    info.location[0].y == info.location[2].y) continue;
		// The legacy shrink decision is per draw. Decline mixed-band layouts.
		float cy = 0.f;
		for (const auto& v : info.location) cy += v.y;
		const int nextBand = cy * .25f >= Environment.screenHeight * .60f;
		if (band >= 0 && band != nextBand) return;
		band = nextBand;
		if (std::any_of(sources.begin(), sources.end(), [&](const auto& s) {
			return s.handle == info.textureHandle;
		})) continue;
		auto image = mc2::textures::image(info.textureHandle);
		if (!image || image->vkFormat != 37 || image->width <= 0 || image->height <= 0 ||
		    image->pixels.size() != static_cast<size_t>(image->width) * image->height * 4) return;
		while (tile < static_cast<uint32_t>(std::max(image->width, image->height))) tile *= 2;
		sources.push_back({info.textureHandle, std::move(image)});
	}
	if (sources.empty()) return;
	uint32_t cells = 1;
	while (static_cast<size_t>(cells) * cells < sources.size()) cells *= 2;
	if (tile > RenderCore::kKtxMaxEdge / cells) return;
	const uint32_t edge = tile * cells;
	std::vector<DWORD> pixels(static_cast<size_t>(edge) * edge, 0);
	for (size_t s = 0; s < sources.size(); ++s) {
		const auto& image = *sources[s].image;
		const uint32_t ox = static_cast<uint32_t>(s % cells) * tile, oy = static_cast<uint32_t>(s / cells) * tile;
		for (int y = 0; y < image.height; ++y)
			for (int x = 0; x < image.width; ++x) {
				const auto* p = image.pixels.data() + (static_cast<size_t>(y) * image.width + x) * 4;
				pixels[static_cast<size_t>(oy + y) * edge + ox + x] =
					(static_cast<DWORD>(p[3]) << 24) | (static_cast<DWORD>(p[0]) << 16) | (static_cast<DWORD>(p[1]) << 8) | p[2];
			}
	}
	auto atlas = std::make_unique<StaticInfo>();
	atlas->textureHandle = mc2::textures::fromRawPixels(pixels.data(), gos_Texture_Alpha, 0, edge, 4, "generated/hud/frame-atlas");
	if (!atlas->textureHandle || atlas->textureHandle >= mc2::textures::kTextureAssetLimit) {
		atlas->textureHandle = 0;
		return;
	}
	for (int i = 0; i < staticCount; ++i) {
		const auto& info = staticInfos[i];
		if (&info == dynamic) frameSplit = static_cast<long>(frameVertices.size());
		if (&info == dynamic || info.location[0].x == info.location[2].x ||
		    info.location[0].y == info.location[2].y) continue;
		const auto source = std::find_if(sources.begin(), sources.end(), [&](const auto& s) {
			return s.handle == info.textureHandle;
		});
		const size_t s = static_cast<size_t>(source - sources.begin());
		for (auto v : info.location) {
			// Whole source images preserve the original texel centers exactly.
			// Texel coordinates snapped to 1/16 texel: a quad edge on a texel boundary must not land a float-rounding ulp short
			// of it, or the pixel on that edge samples the neighbouring texel (a 1 px line).
			const float tu = std::round(v.u * source->image->width * 16.0f) / 16.0f, tv = std::round(v.v * source->image->height * 16.0f) / 16.0f;
			v.u = (tu + (s % cells) * tile) / edge;
			v.v = (tv + (s / cells) * tile) / edge;
			frameVertices.push_back(v);
		}
	}
	if (!dynamic) frameSplit = static_cast<long>(frameVertices.size());
	frameAtlas = std::move(atlas);
	frameSolid.clear();
	if (mc2::gate::get<"MC2_HUD_SKIP">()) {
		frameEdge = edge;
		frameSolid.resize(pixels.size());
		std::transform(pixels.begin(), pixels.end(), frameSolid.begin(), [](DWORD p) { return static_cast<uint8_t>((p >> 24) == 255); });
	}
	if (mc2_diag::tagRequested("HUD_FRAME"))
	MC2_LOG(Render, Info, "[HUD_FRAME] pieces={} textures={} atlas={}x{} submissions={} scale={:.3f}",
		frameVertices.size() / 4, sources.size(), edge, edge,
		static_cast<int>(frameSplit > 0) + static_cast<int>(static_cast<size_t>(frameSplit) < frameVertices.size()), frameScale);
}


void ControlGui::publishHudMask()
{
	if (!mc2::gate::get<"MC2_HUD_SKIP">()) return;
	ZoneScopedN("ControlGui::publishHudMask");
	const int w = Environment.drawableWidth, h = Environment.drawableHeight;
	int bx = 0, by = 0, bw = w, bh = h;
	// Nothing is marked unless render() is sure to draw the stock frame over the whole screen as baked.
	if (!drawGUIOn || gos::visual_capture::cleanFrame() || CampaignHud::active() || !frameAtlas || frameSolid.empty() ||
	    frameScale != gos_GetHudScale() || frameWidth != Environment.screenWidth || frameHeight != Environment.screenHeight ||
	    Environment.screenWidth <= 0 || Environment.screenHeight <= 0 || gos_IsUiCanvasActive() ||
	    tune_mode::activeSceneRect(w, h, bx, by, bw, bh)) return;
	bx = by = 0; bw = w; bh = h;
	gos_ComputeHudCanvasBox(w, h, &bx, &by, &bw, &bh);
	// A HUD point as flushHUDBatch moves it: the bottom band shrinks, then the HUD canvas. HUD points are in screen units (800x600 in a
	// player's start whatever the window), the rectangles in drawable pixels.
	const float sw = static_cast<float>(Environment.screenWidth), sh = static_cast<float>(Environment.screenHeight);
	const auto place = [&](float& x, float& y, float centroidY) {
		HudImGui::hudShrinkPoint(x, y, centroidY);
		x = x * static_cast<float>(bw) / sw + bx;
		y = y * static_cast<float>(bh) / sh + by;
	};
	// Per opaque piece: the four screen edges, then the texel u,v at the top left, top right and bottom left (rectangles: none).
	struct Piece { float l, t, r, b, uv[6]; bool textured; bool operator==(const Piece&) const = default; };
	std::vector<Piece> pieces;
	for (long i = 0; i < rectCount; i++) {
		if ((static_cast<uint32_t>(rectInfos[i].color) >> 24) != 255) continue;
		const GUI_RECT& r = rectInfos[i].rect;
		// drawRect clips to the screen before drawing; the mask must use the same clipped rectangle
		const long maxX = Environment.screenWidth, maxY = Environment.screenHeight;
		const long cl = std::clamp(r.left, 0L, maxX), cr = std::clamp(r.right, 0L, maxX);
		const long ct = std::clamp(r.top, 0L, maxY), cb = std::clamp(r.bottom, 0L, maxY);
		if (cr <= cl || cb <= ct) continue;
		Piece p{static_cast<float>(cl), static_cast<float>(ct), static_cast<float>(cr), static_cast<float>(cb), {}, false};
		const float cy = (p.t + p.b) * 0.5f;
		place(p.l, p.t, cy); place(p.r, p.b, cy);
		pieces.push_back(p);
	}
	for (size_t q = 0; q + 4 <= frameVertices.size(); q += 4) {
		const gos_VERTEX* v = &frameVertices[q];
		float x[4], y[4], cy = 0.0f;
		for (int k = 0; k < 4; ++k) cy += v[k].y * 0.25f;
		for (int k = 0; k < 4; ++k) { x[k] = v[k].x; y[k] = v[k].y; place(x[k], y[k], cy); }
		Piece p{*std::min_element(x, x + 4), *std::min_element(y, y + 4), *std::max_element(x, x + 4), *std::max_element(y, y + 4), {}, true};
		int corners = 0;
		for (int k = 0; k < 4; ++k) {
			const bool left = std::abs(x[k] - p.l) < 0.01f, top = std::abs(y[k] - p.t) < 0.01f;
			if ((!left && std::abs(x[k] - p.r) >= 0.01f) || (!top && std::abs(y[k] - p.b) >= 0.01f) || (v[k].argb >> 24) != 255) break;
			const int c = top ? (left ? 0 : 1) : (left ? 2 : 3);
			if (c < 3) { p.uv[2 * c] = v[k].u; p.uv[2 * c + 1] = v[k].v; }
			corners |= 1 << c;
		}
		if (corners == 15) pieces.push_back(p);	// a turned or see-through quad hides nothing
	}
	static std::vector<Piece> madeFrom;
	static std::vector<mc2::hud_mask::Rect> made;
	static uint32_t madeAtlas = 0;
	static int madeW = 0, madeH = 0;
	if (pieces != madeFrom || madeAtlas != frameAtlas->textureHandle || madeW != w || madeH != h) {
		madeFrom = pieces; madeAtlas = frameAtlas->textureHandle; madeW = w; madeH = h;
		std::vector<uint8_t> solid(static_cast<size_t>(w) * h, 0);
		for (const Piece& p : pieces) {
			const int x0 = std::max(0, static_cast<int>(std::ceil(p.l - 0.5f))), x1 = std::min(w, static_cast<int>(std::ceil(p.r - 0.5f)));
			const int y0 = std::max(0, static_cast<int>(std::ceil(p.t - 0.5f))), y1 = std::min(h, static_cast<int>(std::ceil(p.b - 0.5f)));
			for (int y = y0; y < y1; ++y)
				for (int x = x0; x < x1; ++x) {
					if (p.textured) {
						const float s = (x + 0.5f - p.l) / (p.r - p.l), t = (y + 0.5f - p.t) / (p.b - p.t);
						const float u = p.uv[0] + s * (p.uv[2] - p.uv[0]) + t * (p.uv[4] - p.uv[0]);
						const float tv = p.uv[1] + s * (p.uv[3] - p.uv[1]) + t * (p.uv[5] - p.uv[1]);
						const uint32_t tx = std::min(frameEdge - 1, static_cast<uint32_t>(std::max(0.0f, u * frameEdge)));
						const uint32_t ty = std::min(frameEdge - 1, static_cast<uint32_t>(std::max(0.0f, tv * frameEdge)));
						if (!frameSolid[static_cast<size_t>(ty) * frameEdge + tx]) continue;
					}
					solid[static_cast<size_t>(y) * w + x] = 1;
				}
		}
		// The reach of what runs over the scene after the ground: shadow softening (26 px at 1080 lines), SMAA medium (18), sharpening (2).
		const int inset = (26 * h + 540) / 1080 + 24;
		made = mc2::hud_mask::inner(solid, w, h, inset);
		for (auto& r : made) r.y = h - r.y - r.h;   // the scene is stored bottom row first
		long long area = 0;
		for (const auto& r : made) area += static_cast<long long>(r.w) * r.h;
		mc2::fmt::print_err("[HUD_SKIP] pieces={} rects={} pixels={} of {} inset={}\n", pieces.size(), made.size(), area, static_cast<long long>(w) * h, inset);
	}
	mc2::hud_mask::publish(w, h, made);
}


void ControlGui::initStatics( FitIniFile& file )
{
	ZoneScopedN("ControlGui::initStatics");
	frameAtlas.reset();
	frameVertices.clear();

	if ( infoWnd )
		infoWnd->setUnit( nullptr );

	if ( staticInfos )
		staticInfos.reset();
	staticInfos = nullptr;

	if ( objectiveInfos )
		objectiveInfos.reset();

	objectiveInfos = nullptr;

	if ( videoInfos )
		videoInfos.reset();

	videoInfos = nullptr;

	if ( timerInfos )
		timerInfos.reset();

	timerInfos = nullptr;

	if ( missionStatusInfos )
		missionStatusInfos.reset();

	missionStatusInfos = nullptr;

	staticCount = 0;

	{
		ZoneScopedN("ControlGui::initStatics staticsHeader");
		file.seekBlock( "Statics" );
		staticCount = layoutCount(file, "staticCount", 21);
	}

	staticInfos = std::make_unique_for_overwrite<StaticInfo[]>(staticCount);

	for ( int i = 0; i < staticCount; i++ )
	{
		ZoneScopedN("ControlGui::initStatics static");
		char buffer[32];
		mc2::fmt::to_buf(buffer, "Static{:d}", mc2::fmt::as_i32(i));

		staticInfos[i].init( file, buffer ,hiResOffsetX, hiResOffsetY);
	}

	if ( staticCount > 20 )
		staticInfos[20].showGUIWindow( 0 );

	{
		ZoneScopedN("ControlGui::initStatics helpText");
	if ( NO_ERR != file.seekBlock( "HelpText" ) )
	{
		Assert( 0, 0, "couldn't find the help text block in the layout file" );
	}

	file.readIdLong( "HelpTextLeft", 	HELPAREA_LEFT );
	file.readIdLong( "HelpTextBottom", 	HELPAREA_BOTTOM );
	
	HELPAREA_LEFT		+= hiResOffsetX;
	HELPAREA_BOTTOM		+= hiResOffsetY;
	}

	{
		ZoneScopedN("ControlGui::initStatics resourcePoints");
	if ( NO_ERR != file.seekBlock( "ResourcePoints" ) )
	{
		Assert( 0, 0, "couldn't find the help text block in the layout file" );
	}

	file.readIdLong( "RPTextLeft", 	RPLEFT );
	file.readIdLong( "RPTextTop", 	RPTOP );

	RPLEFT	+= hiResOffsetX; 
	RPTOP 	+= hiResOffsetY; 								 

	//TUTORIAL!!
	rpCallout.rect.left = RPLEFT;
	rpCallout.rect.right = RPLEFT;
	rpCallout.rect.top = RPTOP;
	rpCallout.rect.bottom = RPTOP;
	}

	char blockName[64];
	int i = 0;

	{
		ZoneScopedN("ControlGui::initStatics objectives");
	if ( NO_ERR != file.seekBlock( "Objectives" ) )
	{
		Assert( 0, 0, "couldn't find the objective block in the button layout file" );
	}

	objectiveInfoCount = layoutCount(file, "ObjStaticCount");
	file.readIdLong( "ObjectiveLeft", 	OBJECTIVESLEFT );
	
	file.readIdLong( "ObjectiveSkip", 	OBJECTIVESSKIP );
	file.readIdLong( "SecondObjSkip", 	OBJEECTIVESHEADERSKIP );
	file.readIdLong( "totalRight", 		OBJECTIVESTOTALRIGHT );
	
	file.seekBlock( "PrimaryObjHeader" );
	file.readIdLong( "HeaderLeft", 	OBJECTIVEHEADERLEFT );
	file.readIdLong( "HeaderTop", 	OBJECTIVESTOP );

	objectiveInfos = std::make_unique_for_overwrite<StaticInfo[]>(objectiveInfoCount + 3);
	i = 0;
	for (; i < objectiveInfoCount; i++ )
	{
		mc2::fmt::to_buf(blockName, "ObjStatic{:d}", mc2::fmt::as_i32(i));
		objectiveInfos[i].init( file, blockName );
	}

	objectiveInfos[i++].init( file, "PrimaryObjBox" );
	file.readIdLong( "objBoxSkip", OBJECTIVEBOXSKIP );
	objectiveInfos[i++].init( file, "PrimaryObjCheck" );
	file.readIdLong( "objBoxSkip", OBJECTIVECHECKSKIP );
	objectiveInfos[i++].init( file, "PrimaryObjX" );

	objectiveInfoCount = i;
	for (int marker = objectiveInfoCount - 3; marker < objectiveInfoCount; ++marker)
		makeObjectiveMarkerTransparent(objectiveInfos[marker]);
	}

	{
		ZoneScopedN("ControlGui::initStatics video");
	if ( NO_ERR != file.seekBlock( "VideoWindow" ) )
	{
		Assert( 0, 0, "couldn't find th videoWindow block in the button layout file" );
	}
	videoInfoCount = layoutCount(file, "VideoStaticCount");
	file.readIdLong( "left", 	videoRect.left );
	file.readIdLong( "right", 	videoRect.right );
	file.readIdLong( "top", 	videoRect.top );
	file.readIdLong( "bottom", 	videoRect.bottom );
	// NOTE: videoRect is stored in layout-file-native (800x600-era)
	// coordinates. hiResOffsetX/Y are NOT added here because
	// initStatics runs before swapResolutions — at this point both
	// offsets are still 0. The real offset is applied lazily at
	// playMovie() time, when swapResolutions has already finalised
	// hiResOffsetX/Y with the +x_correction/+y_correction adjustment.

	file.seekBlock( "VideoTextBox" );
	file.readIdLong( "left", 	videoTextRect.left );
	file.readIdLong( "right", 	videoTextRect.right );
	file.readIdLong( "top", 	videoTextRect.top );
	file.readIdLong( "bottom", 	videoTextRect.bottom );
	// Same timing issue as videoRect above: apply hiResOffset at use site.


	if ( videoInfoCount )
	{
		videoInfos = std::make_unique_for_overwrite<StaticInfo[]>(videoInfoCount);
		for ( i = 0; i < videoInfoCount; i++ )
		{
			mc2::fmt::to_buf(blockName, "VideoStatic{:d}", mc2::fmt::as_i32(i));
			videoInfos[i].init( file, blockName );
		}
	}
	}

	{
		ZoneScopedN("ControlGui::initStatics missionTimer");
		file.seekBlock( "MissionTimer" );
		file.readIdLong( "left", 	timerRect.rect.left );
		file.readIdLong( "top", 	timerRect.rect.top );
		file.readIdLong( "color", timerRect.color );
		timerInfoCount = layoutCount(file, "TimerStaticCount");
		timerRect.rect.left += hiResOffsetX;
		timerRect.rect.right += hiResOffsetX;
		timerRect.rect.top += hiResOffsetY;
		timerRect.rect.bottom += hiResOffsetY;

		if ( timerInfoCount )
		{
			timerInfos = std::make_unique_for_overwrite<StaticInfo[]>(timerInfoCount);
			for ( i = 0; i < timerInfoCount; i++ )
			{
				mc2::fmt::to_buf(blockName, "TimerStatic{:d}", mc2::fmt::as_i32(i)); 
				timerInfos[i].init( file, blockName, hiResOffsetX, hiResOffsetY );
			}
		}
	}

	{
		ZoneScopedN("ControlGui::initStatics missionResults");
		file.seekBlock( "MissionResults" );
		missionStatusInfoCount = layoutCount(file, "ResultsStaticCount", 1);
		if ( missionStatusInfoCount )
		{
			missionStatusInfos = std::make_unique_for_overwrite<StaticInfo[]>(missionStatusInfoCount );
			for ( i = 0; i < missionStatusInfoCount; i++ )
			{
				mc2::fmt::to_buf(blockName, "ResultsStatic{:d}", mc2::fmt::as_i32(i));
				missionStatusInfos[i].init( file, blockName );

			}
		}

		file.seekBlock( "ResultsTextBox" );
		file.readIdLong( "left", missionStatusRect.rect.left );	
		file.readIdLong( "right", missionStatusRect.rect.right );	
		file.readIdLong( "top", missionStatusRect.rect.top );	
		file.readIdLong( "bottom", missionStatusRect.rect.bottom );	
		file.readIdLong( "ResultsTextColor", missionStatusRect.color );	
	}

	{
		ZoneScopedN("ControlGui::initStatics chatWidgets");
		file.seekBlock( "ChatPlayerNameRect" );
		long left, top, width, height;
		file.readIdLong( "xlocation", left );
		file.readIdLong( "yLocation", top );
		file.readIdLong( "Width", width );
		file.readIdLong( "Height", height );

		(static_cast<aObject*>(&playerNameEdit))->init( left+2, top, width, height );
		playerNameEdit.setFont( IDS_CHAT_PLAYERNAME_FONT );
		timerFont.init( IDS_OUTLINE_CHAT_FONT );
		int fontHeight = playerNameEdit.getFontObject()->height();
		playerNameEdit.resize( playerNameEdit.width(), fontHeight );
		playerNameEdit.setTextColor( 0xffffffff );

		file.seekBlock( "ChatTextRect" );
		file.readIdLong( "xlocation", left );
		file.readIdLong( "yLocation", top );
		file.readIdLong( "Width", width );
		file.readIdLong( "Height", height );

		(static_cast<aObject*>(&chatEdit))->init( left, top, width, height );
		chatEdit.font.init( IDS_OUTLINE_CHAT_FONT );
		chatEdit.setColor( 0xffffffff );
		chatEdit.resize( chatEdit.width(), fontHeight );

		(static_cast<aObject*>(&personalEdit))->init( left, top, width, height );
		personalEdit.setFont( IDS_OUTLINE_CHAT_FONT );
		personalEdit.setTextColor( 0xffffffff );
		personalEdit.resize( personalEdit.width(), fontHeight );

		personalEdit.setColor( 0 );// make tranparent
	}
}

void ControlGui::initRects( FitIniFile& file )
{
	ZoneScopedN("ControlGui::initRects");
	if ( rectInfos )
		rectInfos.reset();

	rectInfos = nullptr;
	rectCount = 0;
	
	if ( NO_ERR != file.seekBlock( "Rects" ) ) {
		// Input and the tactical map always read rect zero.
		rectCount = 1;
		rectInfos = std::make_unique<RectInfo[]>(rectCount);
		return;
	}

	{
		ZoneScopedN("ControlGui::initRects header");
		rectCount = layoutCount(file, "rectCount", 1);
	}

	if ( rectCount )
	{
		rectInfos = std::make_unique<RectInfo[]>(rectCount);
		char buffer[32];
		for ( int i = 0; i < rectCount; i++ )
		{
			ZoneScopedN("ControlGui::initRects rect");
			mc2::fmt::to_buf(buffer, "Rect{:d}", mc2::fmt::as_i32(i));
			if ( NO_ERR != file.seekBlock( buffer ) )
			{
				Assert( 0, i, "couldn't find the rect block" );
				return;
			}

			file.readIdLong( "left", 	rectInfos[i].rect.left );
			file.readIdLong( "top", 	rectInfos[i].rect.top );
			file.readIdLong( "right", 	rectInfos[i].rect.right );
			file.readIdLong( "bottom", 	rectInfos[i].rect.bottom );
			file.readIdLong( "color", rectInfos[i].color );
			
			rectInfos[i].rect.left		+= hiResOffsetX;
			rectInfos[i].rect.top		+= hiResOffsetY; 
			rectInfos[i].rect.right     += hiResOffsetX; 
			rectInfos[i].rect.bottom    += hiResOffsetY; 
			
		}

		tacMap.setPos( rectInfos[0].rect );
	}
}

// Loads the HUD layout for the logical canvas: buttons, statics, rectangles, texts, info window and tactical map.
void ControlGui::swapResolutions()
{
	const int resolutionX = Environment.screenWidth;
	const int resolutionY = Environment.screenHeight;
	int x_correction = 0;
	int y_correction = 0;

	char path[256];
	FitIniFile buttonFile;
	const auto openLayout = [&]( int layoutWidth )
	{
		mc2::fmt::to_buf(path, "{}buttonlayout{:d}.fit", mc2::fmt::safe(artPath), layoutWidth);
		return NO_ERR == buttonFile.open( path );
	};

	// The layout of this canvas width, 1920 for a width that has none.
	static constexpr int layoutWidths[] = { 640, 800, 1024, 1280, 1600, 1920 };
	const bool hasOwnLayout = std::ranges::find( layoutWidths, resolutionX ) != std::end( layoutWidths );
	if ( !openLayout( hasOwnLayout ? resolutionX : 1920 ) )
	{
		// The file is missing: take the largest smaller layout there is.
		static constexpr int fallbackWidths[] = { 1920, 1680, 1600, 1440, 1366, 1280, 1024, 800, 640 };
		const auto fallback = std::ranges::find_if( fallbackWidths,
			[&]( int layoutWidth ) { return layoutWidth < resolutionX && openLayout( layoutWidth ); } );
		if ( fallback != std::end( fallbackWidths ) )
		{
			MC2_LOG(Core, Debug, "controlgui: buttonlayout{:d}.fit missing, fell back to buttonlayout{:d}.fit", resolutionX, *fallback);
		}
		else
		{
			char error[256];
			mc2::fmt::to_buf(error, "couldn't find the file buttonlayout{:d}.fit (no fallback found)", resolutionX);
			Assert( 0, 0, error );
		}
	}

	//------------------------------------
	//Get the Resolution Centering Values
	long result = buttonFile.seekBlock("HiresOffsets");
	if (result == NO_ERR)
	{
		result = buttonFile.readIdLong("xOffset",hiResOffsetX);
		if (result != NO_ERR)
			hiResOffsetX = 0;
			
		result = buttonFile.readIdLong("yOffset",hiResOffsetY);
		if (result != NO_ERR)
			hiResOffsetY = 0;
	}
	else
	{
		hiResOffsetX = hiResOffsetY = 0;
	}

	if ( resolutionX == 640 || resolutionX == 800 || resolutionX == 1024 ||
		resolutionX == 1280 || resolutionX == 1600 )
	{
		int baseline = 768;
		if ( resolutionX == 640 )
			baseline = 480;
		else if ( resolutionX == 800 )
			baseline = 600;
		y_correction = resolutionY - baseline - hiResOffsetY;
    } else {
		y_correction = resolutionY - 768 - hiResOffsetY;
		x_correction = ( resolutionX - 1600 - hiResOffsetX ) / 2;
    }
	
	hiResOffsetY = hiResOffsetY + y_correction;
	hiResOffsetX = hiResOffsetX + x_correction;
		
	infoWnd->init( buttonFile );


	if ( NO_ERR != buttonFile.seekBlock( "Fonts" ) )
		Assert( 0, 0, "couldn't find the font block" );


	long fontID;
	buttonFile.readIdLong( "HelpFont", fontID );
	helpFont.init( fontID );

	buttonFile.readIdLong( "ObjectiveFont", fontID );
	guiFont.init( fontID );
	
	buttonFile.readIdLong( "vehicleFont", fontID );
	vehicleFont.init( fontID );

	buttonFile.readIdLong( "MissionResultsFont", fontID );
	missionResultsFont.init( fontID );

	result = buttonFile.seekBlock( "ControlButtons" );
	if ( result != NO_ERR )
	{
		Assert( 0, 0, "Control button block not found" );
	}

	// These arrays persist across resolution changes and the HUD uses fixed indices.
	long buttonCount = LAST_COMMAND;

	// clean up old texture memeory
	if ( buttonData )
	{
		for ( int i = 0; i < buttonCount; i++ )
		{
			if ( buttonData[i].textureHandle )
				mc2::textures::release( buttonData[i].textureHandle );
		}
	}

	if ( vehicleData )
	{
		for ( int i = 0; i < LAST_VEHICLE; i++ )
		{
			if ( vehicleData[i].textureHandle )
				mc2::textures::release( vehicleData[i].textureHandle );
		}
	}

	if ( !buttons )
		buttons = std::make_unique_for_overwrite<ControlButton[]>(buttonCount);
	if ( !buttonData )
		buttonData = std::make_unique_for_overwrite<ButtonData[]>(buttonCount);
	
	memset( buttonData.get(), 0, buttonCount * sizeof( ButtonData ) );

	ControlButton::initButtons( buttonFile, buttonCount, buttons.get(), buttonData.get(), "Button" );

	//getButton( REPAIR )->setColor( 0 );
	if ( auto* salvage = getButton( SALVAGE ) )
		salvage->setColor( 0 );
	
	 result = buttonFile.seekBlock( "VehicleButtons" );
	 if ( result != NO_ERR )
	 {
		 Assert( 0, 0, "No Vehicle Buttons" );
	 }

	 buttonCount = LAST_VEHICLE;

	 if ( !vehicleButtons )
		vehicleButtons = std::make_unique_for_overwrite<ControlButton[]>(buttonCount);
	 if ( !vehicleData )
		vehicleData = std::make_unique_for_overwrite<ButtonData[]>(buttonCount);
	 memset( vehicleData.get(), 0, buttonCount * sizeof( ButtonData ) );

	ControlButton::initButtons( buttonFile, buttonCount, vehicleButtons.get(), vehicleData.get(), "Vehicle" );
	
	if ( auto* tacmapTab = getButton( TACMAP_TAB ) )
		tacmapTab->press( true );
	loadSupportPage2();

	// slice C site 8 (default tab): (re)build the registry whenever the button
	// set is (re)built — swapResolutions re-enters here. Registration is
	// unconditional (cheap, inert when the gate is off); the registry is only
	// CONSULTED under MC2_HUD_IMGUI_TABS. Active index resets to 0 ("tacmap"),
	// matching the legacy default press above.
	initHudTabRegistry();

	initStatics( buttonFile );
	initRects( buttonFile );

	if ( staticCount > 20 )
		forceGroupBar.init( buttonFile, &staticInfos[20] );
	CampaignHud::load();   // the campaign's own display, when its mod has one

	if ( staticCount > 20 )
		staticInfos[20].showGUIWindow( 0 );
	bakeFrame();

	
	pauseWnd->init( buttonFile );
}
