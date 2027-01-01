#include "Platform/Clock.hpp"
#include "Platform/Memory.hpp"
#include "utils/mc2log.h"
#define LOADSCREEN_CPP
/*************************************************************************************************\
LoadScreen.cpp			: Implementation of the LoadScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include "Platform/LegacyMouse.hpp"
#include"loadscreen.h"
#include "campaign_shell.h"
#include <cmath>
#include"aanimobject.h"
#include"tgainfo.h"
#include"mclib.h"
#include"prefs.h"
#include"multplyr.h"
#include"mission.h"
#include"logisticsdata.h"
#include"gamesound.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "mc2fmt.h"
#include "gos_render.h"
#include "gos_screenshot.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "loading_detail.h"
#include "../GameOS/gameos/load_status.h"
#include "../GameOS/gameos/load_plan.h"
#include "texture_assets.h"
#include "Gates/render_options.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/PlayerSettings.h"
#include "../GuiRuntime/QualityPresets.h"
#include "../GameOS/gameos/gpu_memory_report.h"
#include "imgui.h"
float loadProgress = 0.0f;

long LoadScreen::xProgressLoc = 0;
long LoadScreen::yProgressLoc = 0;
long LoadScreen::xWaitLoc = 0;
long LoadScreen::yWaitLoc = 0;
bool LoadScreen::turnOffAsyncMouse = false;

TGAFileHeader* LoadScreen::progressTextureMemory = nullptr;
TGAFileHeader* LoadScreen::progressBackground = nullptr;
TGAFileHeader* LoadScreen::mergedTexture = nullptr;
TGAFileHeader* LoadScreen::waitingForPlayersMemory = nullptr;
// Owners of the raw TGA buffers the pointers above alias (the header + pixels live in one char block).
static std::unique_ptr<char[]> s_progressBackgroundBuf, s_progressTextureBuf, s_mergedTextureBuf, s_waitingForPlayersBuf;



static std::string s_shownStatus;   // the status line of the last drawn detail block
static bool s_loadingDoorsOpen = true;

bool loadingDoorsOpen() { return s_loadingDoorsOpen; }

static std::string loadingMissionFile()
{
	if ( MPlayer && MPlayer->missionSettings.map[0] )
		return MPlayer->missionSettings.map;
	return LogisticsData::instance ? LogisticsData::instance->getCurrentMission() : std::string();
}

static std::string loadingMissionTitle()
{
	std::string name = LogisticsData::instance ? LogisticsData::instance->getCurrentMissionFriendlyName() : std::string();
	if ( name.empty() && MPlayer && MPlayer->missionSettings.name[0] )
		name = MPlayer->missionSettings.name;
	if ( name.empty() )
		name = loadingMissionFile();
	return name;
}

static std::string loadingDetail()
{
	mc2::loaddetail::Info info;
	info.stage = graphics::loading_label( graphics::loading_phase() );
	const std::string missionName = loadingMissionTitle();
	info.mission = missionName;
	static mc2::load::StatusDwell statusDwell;
	s_shownStatus = statusDwell.show( graphics::loading_phase(), mc2::platform::TicksMilliseconds() );
	mc2::platform::QuerySystemRam( info.ramUsed, info.ramTotal );
	const mc2::gpumem::Snapshot memory = mc2::gpumem::take();
	info.vramUsed = memory.vkUsageBytes;
	info.vramBudget = memory.vkBudgetBytes;
	float drawableWidth = 0.f, drawableHeight = 0.f;
	if ( GuiRuntime::GetDisplaySize( drawableWidth, drawableHeight ) )
	{
		info.width = static_cast<int>( drawableWidth );
		info.height = static_cast<int>( drawableHeight );
	}
	const mc2::options::RenderOptions& options = mc2::options::current();
	info.quality = options.baseQuality;
	info.shadows = options.shadowQuality;
	info.textures = mc2::options::textureTier();
	info.antiAliasing = options.spatialAA;
	const double values[] = { static_cast<double>(mc2::gate::get<"MC2_VEGETATION_MAX">()),
		static_cast<double>(mc2::gate::get<"MC2_SHADOW_ENABLE">()), static_cast<double>(mc2::gate::get<"MC2_VK_POST_SCREENFX_SHADOW">()),
		static_cast<double>(mc2::gate::get<"MC2_CLOUD_SHADOW">()), static_cast<double>(mc2::gate::get<"MC2_SHADOW_MOVER_SAMPLES">()),
		static_cast<double>(mc2::gate::get<"MC2_RENDER_SCALE">()) };
	for (const auto& preset : k_gfxPresets) {
		bool matches = options.baseQuality == preset.baseQuality && options.shadowQuality == preset.shadQual &&
			options.spatialAA == preset.aa;
		for (int i = 0; i < 6; ++i) matches = matches && values[i] == std::atof(preset.values[i]);
		if (matches) info.preset = preset.label;
	}
	return mc2::loaddetail::format( info );
}

static void appendWrappedLines( std::vector<std::string>& out, std::string_view text, float width, int size )
{
	std::vector<std::string> wrapped;
	const std::string owned( text );
	if ( GuiRuntime::CalcUiTextWrapLines( owned.c_str(), width, size, "Agency Regular", wrapped ) )
	{
		out.insert( out.end(), wrapped.begin(), wrapped.end() );
		return;
	}
	const std::size_t maxChars = std::max<std::size_t>( 8, static_cast<std::size_t>( width / ( size * 0.52f ) ) );
	for ( std::size_t begin = 0; ; )
	{
		const std::size_t end = owned.find( '\n', begin );
		const std::string part = owned.substr( begin, end == std::string::npos ? end : end - begin );
		if ( part.empty() )
			out.emplace_back();
		for ( std::size_t p = 0; p < part.size(); p += maxChars )
			out.push_back( part.substr( p, maxChars ) );
		if ( end == std::string::npos )
			break;
		begin = end + 1;
	}
}

static std::string elideToWidth( std::string line, float width, int size )
{
	std::vector<std::string> wrapped;
	const auto fits = [&]( const std::string& candidate )
	{
		if ( GuiRuntime::CalcUiTextWrapLines( candidate.c_str(), width, size, "Agency Regular", wrapped ) )
			return wrapped.size() <= 1;
		return candidate.size() <= std::max<std::size_t>( 8, static_cast<std::size_t>( width / ( size * 0.52f ) ) );
	};
	if ( line.size() <= 3 || fits( line ) )
		return line;
	std::string candidate = std::move( line );
	while ( candidate.size() > 3 && !fits( candidate + "..." ) )
		candidate.pop_back();
	while ( !candidate.empty() && candidate.back() == ' ' )
		candidate.pop_back();
	return candidate + "...";
}

static std::string elideWithSuffix( std::string line, std::string_view suffix, float width, int size )
{
	std::vector<std::string> wrapped;
	const auto fits = [&]( const std::string& candidate )
	{
		if ( GuiRuntime::CalcUiTextWrapLines( candidate.c_str(), width, size, "Agency Regular", wrapped ) )
			return wrapped.size() <= 1;
		return candidate.size() <= std::max<std::size_t>( 8, static_cast<std::size_t>( width / ( size * 0.52f ) ) );
	};
	const std::string ending( suffix );
	while ( !line.empty() && !fits( line + ending ) )
		line.pop_back();
	while ( !line.empty() && line.back() == ' ' )
		line.pop_back();
	return line + ending;
}

static bool renderMenuFontText( aText& label, int boxX, int boxY, int boxWidth, std::string_view text,
                                std::string_view detail, const std::vector<std::string>* goals,
                                std::string_view missionName, float panelBottomPx, float barFraction )
{
	const std::string string( text );
	if ( !GuiRuntime::IsReadyForUiText() )
		return false;
	float sx = 1.f, sy = 1.f, ox = 0.f, oy = 0.f;
	aObject::getCanvasTransform( sx, sy, ox, oy );
	DWORD width = 0, height = 0;
	label.font.getSize( width, height, "Ag" );
	const int fontSize = std::max( 8, static_cast<int>( static_cast<float>( height ? height : 8 ) * sy + 0.5f ) );
	const int align = std::clamp( static_cast<int>( label.alignment ), 0, 2 );
	const float x = boxX * sx + ox, y = boxY * sy + oy, w = boxWidth * sx, h = fontSize * 1.3f;
	const std::uint32_t color = static_cast<std::uint32_t>( label.getColor() );
	const std::uint32_t bright = 0xffe6eef6, stat = 0xffb4c4d4;   // legible on the black panel (the label keeps its authored colour)
	if ( !GuiRuntime::DrawUiText( x, y, w, h, string.c_str(), color, fontSize, align, "Agency Regular" ) )
		return false;
	if ( !s_shownStatus.empty() )
	{
		float labelWidth = static_cast<float>( string.size() ) * fontSize * 0.52f;
		if ( ImFont* font = static_cast<ImFont*>( GuiRuntime::FindUiFont( "Agency Regular", fontSize ) ) )
			labelWidth = font->CalcTextSizeA( static_cast<float>( std::clamp( fontSize, 8, 48 ) ), 1.0e9f, w, string.c_str() ).x;
		float labelX = x;
		if ( align == 1 && w > 0.f )
			labelX = x + std::max( 0.f, w - labelWidth );
		else if ( align == 2 && w > 0.f )
			labelX = x + std::max( 0.f, ( w - labelWidth ) * 0.5f );
		const float statusX = labelX + labelWidth + fontSize * 0.5f;
		const float statusWidth = x + w - statusX;
		if ( statusWidth > 0.f )
		{
			const std::string status = elideToWidth( s_shownStatus, statusWidth, fontSize );
			GuiRuntime::DrawUiText( statusX, y, statusWidth, h, status.c_str(), stat, fontSize, 0, "Agency Regular" );
		}
	}
	// The label's layout rectangle follows the loading frame through fitToWindow.
	// Keep the detail block in that rectangle's column, rather than the full viewport.
	const int detailSize = std::max( 1, static_cast<int>(label.height() * sy / 3.f) );
	const float line = detailSize * 1.3f;
	const float detailWidth = w;
	const float detailX = x;
	// The bar's height is taken off the detail block before any of it is laid out, so goals and detail never run under it.
	const float barGap = fontSize * 0.2f, barHeight = std::max( 3.f, fontSize * 0.25f );
	const bool drawBar = barFraction >= 0.f && y + h + 2.f * barGap + barHeight <= panelBottomPx;
	if ( drawBar )
	{
		const std::uint32_t fill = ( color & 0x00ffffffu ) | 0xff000000u, track = ( color & 0x00ffffffu ) | 0x40000000u;
		GuiRuntime::DrawUiRect( x, y + h + barGap, w, barHeight, track, true );
		GuiRuntime::DrawUiRect( x, y + h + barGap, w * std::clamp( barFraction, 0.f, 1.f ), barHeight, fill, true );
		mc2::load::g_bar.drawn( barFraction );
	}
	const float detailY = y + h + ( drawBar ? 2.f * barGap + barHeight : 0.f );
	const std::size_t fit = panelBottomPx > detailY ? static_cast<std::size_t>( ( panelBottomPx - detailY ) / line ) : 0;
	if ( goals && !goals->empty() )
	{
		struct GoalLayout
		{
			bool valid = false;
			std::string mission;
			std::vector<std::string> goals;
			float width = -1.f, available = -1.f;
			int detailSize = -1;
			int goalSize = 0;
			float goalLine = 0.f;
			std::size_t headerCount = 0;
			std::vector<std::string> lines;
		};
		static GoalLayout layout;
		const float available = panelBottomPx > detailY ? panelBottomPx - detailY : 0.f;
		if ( !layout.valid || layout.mission != missionName || layout.goals != *goals ||
		     layout.width != detailWidth || layout.available != available || layout.detailSize != detailSize )
		{
			std::string header = "Mission";
			if ( !missionName.empty() )
				header += ": " + std::string( missionName );
			const auto wrapAt = [&]( int size, std::vector<std::string>& headerLines,
			                         std::vector<std::vector<std::string>>& goalLines )
			{
				headerLines.clear();
				goalLines.clear();
				appendWrappedLines( headerLines, header, detailWidth, size );
				for ( const std::string& goal : *goals )
				{
					goalLines.emplace_back();
					appendWrappedLines( goalLines.back(), mc2::loaddetail::goalText( goal ), detailWidth, size );
				}
			};
			const auto linesAt = [&]( int size )
			{
				std::vector<std::string> headerLines;
				std::vector<std::vector<std::string>> goalLines;
				wrapAt( size, headerLines, goalLines );
				std::size_t total = headerLines.size();
				for ( const auto& lines : goalLines )
					total += lines.size();
				return total;
			};
			int goalSize = mc2::loaddetail::goalFontSizeToFit( detailSize, available, linesAt );
			const bool cut = goalSize == 0;
			if ( cut )
				goalSize = mc2::loaddetail::minGoalFontSize( detailSize );
			const float goalLine = goalSize * 1.3f;
			const std::size_t goalFit = available > 0.f ? static_cast<std::size_t>( available / goalLine ) : 0;
			std::vector<std::string> headerLines;
			std::vector<std::vector<std::string>> wrappedGoals;
			wrapAt( goalSize, headerLines, wrappedGoals );
			std::vector<std::string> lines;
			std::size_t headerCount = 0;
			if ( !cut )
			{
				headerCount = headerLines.size();
				lines = headerLines;
				for ( const auto& goalLines : wrappedGoals )
					lines.insert( lines.end(), goalLines.begin(), goalLines.end() );
			}
			else
			{
				const std::size_t headerShown = std::min( headerLines.size(), goalFit );
				lines.insert( lines.end(), headerLines.begin(), headerLines.begin() + headerShown );
				headerCount = headerShown;
				std::size_t room = goalFit - headerShown;
				std::size_t goalsShown = 0;
				bool midGoal = false;
				std::size_t lastGoal = 0;
				if ( headerShown == headerLines.size() )
				{
					for ( std::size_t i = 0; i < wrappedGoals.size(); ++i )
					{
						const auto& goalLines = wrappedGoals[i];
						if ( room == 0 )
							break;
						const std::size_t take = std::min( goalLines.size(), room );
						lines.insert( lines.end(), goalLines.begin(), goalLines.begin() + take );
						lastGoal = i;
						room -= take;
						if ( take < goalLines.size() )
						{
							midGoal = true;
							break;
						}
						++goalsShown;
					}
				}
				const std::size_t omitted = headerShown < headerLines.size()
					? goals->size()
					: goals->size() - ( midGoal ? lastGoal + 1 : goalsShown );
				if ( !lines.empty() && ( omitted > 0 || midGoal ) )
					lines.back() = elideWithSuffix( lines.back(), mc2::loaddetail::goalCutSuffix( omitted ), detailWidth, goalSize );
			}
			layout.goalSize = goalSize;
			layout.goalLine = goalLine;
			layout.headerCount = headerCount;
			layout.lines = std::move( lines );
			layout.mission = missionName;
			layout.goals = *goals;
			layout.width = detailWidth;
			layout.available = available;
			layout.detailSize = detailSize;
			layout.valid = true;
		}
		for ( std::size_t index = 0; index < layout.lines.size(); ++index )
			GuiRuntime::DrawUiText( detailX, detailY + static_cast<float>( index ) * layout.goalLine, detailWidth, layout.goalLine,
			                        layout.lines[index].c_str(), index < layout.headerCount ? bright : stat, layout.goalSize, align, "Agency Regular" );
		return true;
	}
	std::vector<std::string> lines;
	for ( std::size_t begin = 0; begin <= detail.size(); )
	{
		const std::size_t end = detail.find( '\n', begin );
		lines.emplace_back( detail.substr( begin, end == std::string::npos ? end : end - begin ) );
		if ( end == std::string::npos )
			break;
		begin = end + 1;
	}
	// The black panel ends below the label: only the detail lines that fit are drawn.
	if ( lines.size() > fit )
		lines.resize( fit );
	const int statSize = std::max( detailSize, std::min( 16, static_cast<int>( line ) ) );
	for ( std::size_t index = 0; index < lines.size(); ++index )
	{
		const bool headline = index == 0;
		GuiRuntime::DrawUiText( detailX, detailY + static_cast<float>( index ) * line, detailWidth, line, lines[index].c_str(),
		                        headline ? bright : stat, statSize, align, "Agency Regular" );
	}
	return true;
}
static LoadScreen* s_loadingScreen = nullptr;
// The wrapper still owns the resolution switch, progress callbacks and ready latch.
// A campaign can replace just the painted frame, including synchronous presents.
static std::unique_ptr<LogisticsScreen> s_loadingPage;
static bool s_captureClosedDoors = false;

std::unique_ptr<LoadScreen> LoadScreenWrapper::enterScreen = nullptr;
std::unique_ptr<LoadScreen> LoadScreenWrapper::exitScreen = nullptr;


extern volatile bool mc2IsInMouseTimer;
extern volatile bool mc2IsInDisplayBackBuffer;

extern void (*AsynFunc)(RECT& WinRect,DDSURFACEDESC2& mouseSurfaceDesc );
extern CPrefs prefs;

void ProgressTimer(	RECT& WinRect,DDSURFACEDESC2& mouseSurfaceDesc );

void MouseTimerInit();
void MouseTimerKill();

LoadScreenWrapper::LoadScreenWrapper()
{
	//How about, for shits and giggles we toss the static members we created for single player when this inits for multiplayer
	// or any other player!!!!
	if ( enterScreen )
		enterScreen.reset();
	if ( exitScreen )
		exitScreen.reset();

	enterScreen = nullptr;
	exitScreen = nullptr;
	enterScreen = std::make_unique_for_overwrite<LoadScreen>();
	exitScreen = std::make_unique_for_overwrite<LoadScreen>();
	bFirstTime = 0;
}

LoadScreenWrapper::~LoadScreenWrapper()
{
	s_loadingDoorsOpen = true;
	s_loadingPage.reset();
	if ( enterScreen )
		enterScreen.reset();
	if ( exitScreen )
		exitScreen.reset();

	enterScreen = nullptr;
	exitScreen = nullptr;
}

void LoadScreenWrapper::init( FitIniFile& file )
{
	enterScreen->init( file );

//	changeRes();
	bFirstTime = 0;
}

void LoadScreenWrapper::changeRes()
{
	constexpr int widths[] = {640, 1024, 1280, 1600, 1920};
	int choice = 4;
	for (int candidate = 0; candidate < 5; ++candidate)
	{
		const long long distance = static_cast<long long>(widths[candidate]) - prefs.resolutionX;
		if (distance >= 0 && distance < 10000)
		{
			choice = candidate;
			break;
		}
	}
	mc2::fmt::print_out("[LOADSCREEN] preference={} canvas={}x{} selected={}\n",
		prefs.resolutionX, Environment.screenWidth, Environment.screenHeight, widths[choice]);

	FitIniFile layout;
	char name[64];
	bool loaded = false;
	for (; choice >= 0; --choice)
	{
		mc2::fmt::to_buf(name, "mcl_loadingscreen_{}", widths[choice]);
		FullPathFileName candidate;
		candidate.init(artPath, name, ".fit");
		if (layout.open(candidate) == NO_ERR)
		{
			loaded = true;
			break;
		}
	}
	if (!loaded)
	{
		Assert(0, 0, "No loading screen layout could be opened");
		return;
	}

	extern char g_dbgLoadScreen[64];
	strncpy(g_dbgLoadScreen, name, sizeof(g_dbgLoadScreen) - 1);
	g_dbgLoadScreen[sizeof(g_dbgLoadScreen) - 1] = '\0';
	// Keep these textures across the pre-mission texture flush.
	exitScreen->init(layout, 0x2);
	exitScreen->setupOutAnims();
	const long width = widths[choice];
	exitScreen->fitToWindow(width, width == 1600 ? 900 : width * 3 / 4);
	LoadScreen::changeRes(layout);
}
void LoadScreen::fitToWindow( long layoutW, long layoutH )
{
	const float sx = static_cast<float>(Environment.screenWidth) / static_cast<float>(layoutW);
	const float sy = static_cast<float>(Environment.screenHeight) / static_cast<float>(layoutH);
	const float s = std::min( sx, sy );
	if ( !( s > 0.f ) || std::fabs( s - 1.f ) < 0.01f )
		return;
	const float offX = ( static_cast<float>(Environment.screenWidth) - layoutW * s ) * 0.5f;
	const float offY = ( static_cast<float>(Environment.screenHeight) - layoutH * s ) * 0.5f;
	auto fit = [&]( aObject& o )
	{
		const float x = o.x(), y = o.y(), w = o.width(), h = o.height();
		o.resize( std::lround( w * s ), std::lround( h * s ) );
		o.moveTo( std::lround( x * s + offX ), std::lround( y * s + offY ) );
	};
	for ( long i = 0; i < staticCount; i++ ) fit( statics[i] );
	for ( long i = 0; i < rectCount; i++ ) fit( rects[i] );
	for ( long i = 0; i < textCount; i++ ) fit( textObjects[i] );
	for ( long i = 0; i < animObjectsCount; i++ ) fit( animObjects[i] );
	fit( text );
	if ( campaignLogo.getTextureHandle() )
		fit( campaignLogo );
}

void LoadScreen::changeRes( FitIniFile& outFile )
{

	s_progressBackgroundBuf.reset();
	progressBackground = nullptr;

	s_waitingForPlayersBuf.reset();
	waitingForPlayersMemory = nullptr;

	if ( !progressBackground )
	{
		char progressPath[256] = {};
		char progressBackgroundPath[256] = {};



		long result = outFile.seekBlock( "LoadingBar" );
		gosASSERT( result == NO_ERR );

		outFile.readIdLong( "XLocation", xProgressLoc );
		outFile.readIdLong( "YLocation", yProgressLoc );
		if ( NO_ERR != outFile.readIdString( "FileName", progressPath, 255 ) ||
			NO_ERR != outFile.readIdString( "BackgroundFileName", progressBackgroundPath, 255) )
			return;


		File tgaFile;
		FullPathFileName path;
		path.init( artPath, progressBackgroundPath, ".tga" );
		if ( NO_ERR != tgaFile.open( path ) )
		{
			char error[256];
			mc2::fmt::to_buf(error, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)));
			Assert( 0, 0, error );
			return;
		}

		long size = tgaFile.fileSize();
	
		s_progressBackgroundBuf = std::make_unique<char[]>(size);
		progressBackground = reinterpret_cast<TGAFileHeader*>(s_progressBackgroundBuf.get());
		tgaFile.read( reinterpret_cast<unsigned char*>(progressBackground), tgaFile.fileSize() );

		tgaFile.close();

		path.init( artPath, progressPath, ".tga" );
		if ( NO_ERR != tgaFile.open( path ) )
		{
			char error[256];
			mc2::fmt::to_buf(error, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)));
			Assert( 0, 0, error );
			return;
		}

		size = tgaFile.fileSize();

		s_progressTextureBuf = std::make_unique<char[]>(size);
		progressTextureMemory = reinterpret_cast<TGAFileHeader*>(s_progressTextureBuf.get());
		tgaFile.read( reinterpret_cast<unsigned char*>(progressTextureMemory), tgaFile.fileSize() );

		s_mergedTextureBuf = std::make_unique<char[]>(size);
		mergedTexture = reinterpret_cast<TGAFileHeader*>(s_mergedTextureBuf.get());
		memcpy( mergedTexture, progressTextureMemory, size );

		tgaFile.close();

		result = outFile.seekBlock( "WaitImage" );
		gosASSERT( result == NO_ERR );
		outFile.readIdString( "FileName", progressPath, 255 );
		outFile.readIdLong( "XLocation", xWaitLoc );
		outFile.readIdLong( "YLocation", yWaitLoc );

		path.init( artPath, progressPath, ".tga" );
		if ( NO_ERR != tgaFile.open( path ) )
		{
			char error[256];
			mc2::fmt::to_buf(error, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)));
			Assert( 0, 0, error );
			return;
		}

		size = tgaFile.fileSize();

		s_waitingForPlayersBuf = std::make_unique<char[]>(size > static_cast<long>(sizeof(TGAFileHeader)) ? size : static_cast<long>(sizeof(TGAFileHeader)));
		waitingForPlayersMemory = reinterpret_cast<TGAFileHeader*>(s_waitingForPlayersBuf.get());
		const long bytesRead = tgaFile.read( reinterpret_cast<unsigned char*>(waitingForPlayersMemory), tgaFile.fileSize() );
		tgaFile.close();

		// A truncated or corrupt header must not drive flipTopToBottom past the buffer.
		const auto& header = *waitingForPlayersMemory;
		const long pixelBytes = header.pixel_depth / 8;
		if ( bytesRead != size || header.width <= 0 || header.height <= 0 || size < static_cast<long>(sizeof(TGAFileHeader)) || ( header.pixel_depth != 24 && header.pixel_depth != 32 ) ||
			static_cast<long long>(header.width) * header.height * pixelBytes > size - static_cast<long>(sizeof(TGAFileHeader)) )
		{
			s_waitingForPlayersBuf.reset();
			waitingForPlayersMemory = nullptr;
			return;
		}

		flipTopToBottom( reinterpret_cast<BYTE*>((waitingForPlayersMemory + 1)), waitingForPlayersMemory->pixel_depth,
			waitingForPlayersMemory->width, waitingForPlayersMemory->height );
	}
}

void LoadScreenWrapper::begin()
{
	waitForResChange = 0;
	s_captureClosedDoors = false;
	s_loadingDoorsOpen = false;
	graphics::set_loading_draw(nullptr);
	bFirstTime = true;

	s_loadingPage = mc2::shell::open( "loading" );
	if ( s_loadingPage ) s_loadingPage->begin();
	enterScreen->begin();
	// Track the load while ordinary frames animate the doors closed.
	graphics::begin_loading_events();
}

void LoadScreenWrapper::update()
{
	if ( loadProgress > 99 )
		soundSystem->playDigitalSample( LOAD_DOORS_OPENING );
	else if ( bFirstTime )
		soundSystem->playDigitalSample( LOAD_DOORS_CLOSING );

	 bFirstTime = 0;

	if ( waitForResChange ) // waiting one more render to force 
	{
		// Two renders, not one: the frame of the update that applied the preferences and built the exit screen comes out without
		// its canvas offset and label, and with no re-present during the load the last frame shown stays up for all of it.
		static int rendersHeld = 0;
		if ( ++rendersHeld < 2 )
			status = RUNNING;
		else
		{
			rendersHeld = 0;
			status = READYTOLOAD;
			waitForResChange = 0;
			s_loadingScreen = Environment.screenWidth == 800 ? enterScreen.get() : exitScreen.get();
			graphics::set_loading_draw([] {
				gos_SetUiCanvasActive(true);
				if (s_loadingScreen) s_loadingScreen->render(0, 0);   // the warm-up frames outlive the screen object's load
			});
		}
	}
	else
	{

	if ( Environment.screenWidth == 800 )
		{
			enterScreen->update();
			status = enterScreen->getStatus();
			if ( status == READYTOLOAD )
			{
				waitForResChange = 1;
				s_captureClosedDoors = true;
				changeRes();
				status = RUNNING;
			}
		}
		else
		{
			exitScreen->update();
			status = exitScreen->getStatus();
		}
	}
}

void LoadScreenWrapper::render( int xOffset, int yOffset )
{
	if ( Environment.screenWidth == 800 )
	{
		enterScreen->render( xOffset, yOffset );
	}
	else
		exitScreen->render( xOffset, yOffset );
}


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
LoadScreen::LoadScreen(  )
{
	progressBackground = nullptr;
	progressTextureMemory = nullptr;
	animIndices = nullptr;
}

//-------------------------------------------------------------------------------------------------

LoadScreen::~LoadScreen()
{
	if (s_loadingScreen == this) {
		s_loadingScreen = nullptr;
		s_loadingDoorsOpen = true;
		graphics::set_loading_draw(nullptr);
	}
	s_progressBackgroundBuf.reset();
	s_progressTextureBuf.reset();
	s_mergedTextureBuf.reset();
	s_waitingForPlayersBuf.reset();
	animIndices.reset();

	waitingForPlayersMemory = progressBackground = progressTextureMemory = mergedTexture = nullptr;
}

void LoadScreen::begin()
{
	for ( int i = 0; i < animObjectsCount; i++ )
	{
		//The assign below will overwrite the assign in defaultConstructor, leaking the memory
		animObjects[i].animInfo.destroy();

		animObjects[i].animInfo = inAnims[animIndices[i]];
		animObjects[i].animInfo.begin();
		animObjects[i].update();
	}

	loadProgress = 0;

	//-----------------------------------------------
	// The native cursor is independent of the loading framebuffer.
	userInput->mouseOn();
}
void LoadScreen::init(FitIniFile& file, DWORD neverFlush)
{
	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button", "Edit", "AnimObject", neverFlush );
	campaignLogo.destroy();
	const auto pack = PlayerFrontEnd::activeModId();
	if ( !pack.empty() && animObjectsCount > 1 )
	{
		const bool wolfman = PlayerFrontEnd::isMc2xCampaign();
		const auto custom = "mods/" + pack + "/data/art/loading_logo.tga";
		const auto logo = PlayerFrontEnd::loadingLogoPath(wolfman, wolfman && fileExists("data/art/mc2x_loadlogo.tga"),
		                                                fileExists(custom.c_str()) ? std::string_view(custom) : std::string_view());
		if ( !logo.empty() )
		{
			// The stock plate crosses the first two upper door tiles.
			const float tile = animObjects[0].width();
			campaignLogo.init( animObjects[0].x() + tile * .84f, animObjects[0].y() + tile * .09f, tile * .41f, tile * .38f );
			campaignLogo.setTexture( logo.c_str() );
			DWORD width = 0, height = 0;
			if ( mc2::textures::logicalSize(campaignLogo.getTextureHandle(), width, height) )
				campaignLogo.setUVs( 0, 0, width - 1, height - 1 );
			campaignLogo.setColor( 0xffffffff );
		}
	}

	file.seekBlock( "AnimationTopOut" );
	outAnims[0].init( &file, "" );

	file.seekBlock( "AnimationBottomOut" );
	outAnims[1].init( &file, "" );

	file.seekBlock( "AnimationLeftOut" );
	outAnims[2].init( &file, "" );

	file.seekBlock( "AnimationRightOut" );
	outAnims[3].init( &file, "" );

	file.seekBlock( "AnimationTopIn" );
	inAnims[0].init( &file, "" );

	file.seekBlock( "AnimationBottomIn" );
	inAnims[1].init( &file, "" );

	file.seekBlock( "AnimationLeftIn" );
	inAnims[2].init( &file, "" );

	file.seekBlock( "AnimationRightIn" );
	inAnims[3].init( &file, "" );

	file.seekBlock( "AnimationTop2In" );
	inAnims[4].init( &file, "" );

	file.seekBlock( "AnimationTop2Out" );
	outAnims[4].init( &file, "" );


	// Stock keeps the "LOADING" text in AnimObject18; MCO ships it as Text0 and has no AnimObjects.
	text.init( &file, NO_ERR == file.seekBlock( "AnimObject18" ) ? "AnimObject18" : "Text0" );
	

	if ( animObjectsCount )
	{
		char blockName[256];
		animIndices = std::make_unique<int[]>(animObjectsCount);
		for ( int i= 0; i < animObjectsCount; i++ )
		{
			mc2::fmt::to_buf(blockName, "AnimObject{:d}", mc2::fmt::as_i32(i));
			file.seekBlock( blockName );
			file.readIdString( "AnimationOut", blockName, 255 );
			if ( strstr( blockName, "2" ) )
				animIndices[i] = 4;
			else if ( strstr( blockName, "Top" ) )
				animIndices[i] = 0;
			else if ( strstr( blockName, "Bottom" ) )
				animIndices[i] = 1;
			else if ( strstr( blockName, "Left" ) )
				animIndices[i] = 2;
			else
				animIndices[i] = 3;
		}
	}

}

void LoadScreen::update()
{
	status = RUNNING;
	LogisticsScreen::update();

	bool bDone = true;
	for ( int i = 0; i < animObjectsCount; i++ )
	{
		bDone &= animObjects[i].isDone();
	}

	if ( bDone )
	{
		if ( loadProgress < 99.f )
		{

			for ( int i = 0; i < animObjectsCount; i++ )
			{
				//The assign below will overwrite the assign in begin, leaking the memory
				animObjects[i].animInfo.destroy();

				animObjects[i].animInfo = outAnims[animIndices[i]];
				animObjects[i].begin();
				animObjects[i].update();
			}

			status = READYTOLOAD;
			const auto prefsStart = mc2::platform::TicksMilliseconds();
			prefs.applyPrefs( true );
			mc2::fmt::print_out("[LAUNCH_UI] preferences_ms={} ready_ms={}\n", mc2::platform::TicksMilliseconds() - prefsStart, mc2::platform::TicksMilliseconds());

			turnOffAsyncMouse = mc2UseAsyncMouse;
			if ( !mc2UseAsyncMouse )
				MouseTimerInit();
			mc2UseAsyncMouse = true;			
			AsynFunc = ProgressTimer;
		}
		else
		{
			loadProgress = 0;
			s_loadingDoorsOpen = true;

			status = NEXT;

			//YIKES!!  We could be checking the if before the null and executing after!!  Block the thread!
			//Wait for thread to finish.
			while (mc2IsInMouseTimer)
				;

			//ONLY set the mouse BLT data at the end of each update.  NO MORE FLICKERING THEN!!!
			// BLOCK THREAD WHILE THIS IS HAPPENING
			mc2IsInDisplayBackBuffer = true;

			AsynFunc = nullptr;
			mc2UseAsyncMouse = turnOffAsyncMouse;
			if ( !mc2UseAsyncMouse)
				MouseTimerKill();

			mc2IsInDisplayBackBuffer = false;

			//Force mouse Cursors to smaller or larger depending on new video mode.
			userInput->initMouseCursors("cursors");
			userInput->mouseOn();
		}
	}
	else
	{
		userInput->mouseOn();
	}
}

static void captureLoadingFrame( std::string_view phase )
{
	if (s_captureClosedDoors && !phase.empty() && mc2::gate::get<"MC2_SCREENSHOT_AT_FRAME">() == -5) {
		static unsigned shot = 0;
		const auto path = mc2::gate::str<"MC2_SCREENSHOT_PATH">() + ".loading" + std::to_string(shot + 1) + ".tga";
		if (gos::screenshot::request(path.c_str())) ++shot;
	}
}

void LoadScreen::render( int x, int y )
{
	// Doors (picture) and the label/detail (menu font) both read the front-end canvas; keep it asserted for every
	// loading frame, including warm-up frames drawn over the first mission frame, until the doors have slid away.
	gos_SetUiCanvasActive( true );
	if ( s_loadingPage && ( this == LoadScreenWrapper::enterScreen.get() || this == LoadScreenWrapper::exitScreen.get() ) )
	{
		s_loadingPage->render( 0, 0 );
		captureLoadingFrame( graphics::loading_phase() );
		return;
	}
	//ignoring animation information...
	// The label is redrawn below in the menu font: stand down the legacy pass's own copy of its block.
	aText* duplicate = nullptr;
	if ( GuiRuntime::IsReadyForUiText() )
		for ( long i = 0; i < textCount; i++ )
			if ( textObjects[i].isShowing() && textObjects[i].x() == text.x() && textObjects[i].y() == text.y() &&
			     textObjects[i].width() == text.width() && textObjects[i].height() == text.height() )
				duplicate = textObjects + i;
	const auto phase = graphics::loading_phase();
	const std::string missionName = loadingMissionTitle();
	const auto& goals = mc2::loaddetail::goalsFor( loadingMissionFile() );
	const bool showGoals = !goals.empty() && ( !phase.empty() || !loadingDoorsOpen() );
	if ( duplicate )
		duplicate->showGUIWindow( false );
	if ( phase.empty() && !showGoals ) LogisticsScreen::render();
	else LogisticsScreen::renderLegacy();
	if ( duplicate )
		duplicate->showGUIWindow( true );

	// MCO's mcl_loadingscreen.fit has no AnimObjects: animObjects is null, so no slide offset.
	int curX = animObjectsCount ? static_cast<int>(animObjects[0].animInfo.getXDelta()) : 0;
	int curY = animObjectsCount ? static_cast<int>(animObjects[0].animInfo.getYDelta()) : 0;
	if ( !phase.empty() && campaignLogo.getTextureHandle() )
	{
		drawRect( {campaignLogo.globalX(), campaignLogo.globalY(), campaignLogo.globalRight(), campaignLogo.globalBottom()}, 0xff101518 );
		campaignLogo.render();
	}
	text.move( x + curX, y + curY );
	// Keep the stock localized label and colour; only the trailing dots vary with wall time.
	std::string label = text.text;
	while (!label.empty() && (label.back() == '.' || label.back() == ' ')) label.pop_back();
	label += " " + std::string(graphics::loading_dots(mc2::platform::TicksMilliseconds()), '.');
	const int boxWidth = std::max(static_cast<int>(text.width()), static_cast<int>(text.font.width("Terrain textures")));
	const int boxX = std::clamp(static_cast<int>(text.x() + (text.width() - boxWidth) / 2), 0,
	                          std::max(0, Environment.screenWidth - boxWidth));
	const int lineHeight = static_cast<int>(text.font.height()) + 2;
	const int boxY = std::min(static_cast<int>(text.y()), Environment.screenHeight - 2 * lineHeight);
	// The art's black panel runs about 3.3 label heights below the label's top.
	float panelSx = 1.f, panelSy = 1.f, panelOx = 0.f, panelOy = 0.f;
	aObject::getCanvasTransform(panelSx, panelSy, panelOx, panelOy);
	const float panelBottomPx = (boxY + text.height() * 3.3f) * panelSy + panelOy;
	const std::vector<std::string>* goalLines = showGoals ? &goals : nullptr;
	const bool showDetail = !phase.empty() || showGoals;
	std::string detail;
	if (showDetail) detail = loadingDetail();
	else s_shownStatus.clear();
	// A fresh mission load only (the bar is begun by the mission's own load start); the shader count joins once it is known.
	float barFraction = -1.f;
	if (!phase.empty() && mc2::load::g_bar.active()) {
		const mc2::load::StatusSnapshot shaders = mc2::load::status();
		if (shaders.step == mc2::load::Step::Shaders) mc2::load::g_bar.shaders(shaders.done, shaders.total);
		barFraction = static_cast<float>(mc2::load::g_bar.fraction(mc2::platform::TicksMilliseconds()));
	}
	if (!renderMenuFontText(text, boxX, boxY, boxWidth, label, detail, goalLines, missionName, panelBottomPx, barFraction)) {
		text.font.render(label.c_str(), boxX, boxY, boxWidth, lineHeight, text.getColor(), false, text.alignment);
		if (showDetail) {
			const auto stage = graphics::loading_label(phase);
			text.font.render(stage.data(), boxX, boxY + lineHeight, boxWidth, lineHeight, text.getColor(), false, text.alignment);
		}
		// Below the stage line, all in canvas units (panelBottomPx is scaled, so the panel's own canvas bottom is used).
		const int barTop = boxY + (showDetail ? 2 : 1) * lineHeight + 2, barHeight = std::max(3, lineHeight / 4);
		if (barFraction >= 0.f && barTop + barHeight <= static_cast<int>(boxY + text.height() * 3.3f)) {
			drawRect({boxX, barTop, boxX + boxWidth, barTop + barHeight}, (text.getColor() & 0x00ffffffu) | 0x40000000u);
			drawRect({boxX, barTop, boxX + static_cast<int>(boxWidth * std::clamp(barFraction, 0.f, 1.f)), barTop + barHeight}, text.getColor() | 0xff000000u);
			mc2::load::g_bar.drawn(barFraction);
		}
	}
	captureLoadingFrame( phase );
	text.move( -x - curX, -y - curY);
}

// The load screen draws its own progress bar; the mouse code still wants a function to call.
void ProgressTimer( RECT&, DDSURFACEDESC2& )
{
}

void LoadScreen::setupOutAnims()
{
	for ( int i = 0; i < animObjectsCount; i++ )
	{
		//The assign below will overwrite the assign in begin, leaking the memory
		animObjects[i].animInfo.destroy();

		animObjects[i].animInfo = outAnims[animIndices[i]];
		animObjects[i].begin();
		animObjects[i].update();
	}
}

//*************************************************************************************************
// end of file ( LoadScreen.cpp ) 
