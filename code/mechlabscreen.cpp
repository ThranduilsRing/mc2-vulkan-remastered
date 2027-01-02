#include "game_rules.h"
#include "Gates/preferences_legacy.h"
#define MECHLABSCREEN_CPP
/*************************************************************************************************\
MechLabScreen.cpp			: Implementation of the MechLabScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"mechlabscreen.h"
#include "logistics_blank_rects.h"
#include "mechlab_rows.h"
#include "../gui/PlayerChrome.h"
#include <algorithm>
#include <array>
#include <map>
#include <format>
#include <string>
#include <string_view>
#include "Gates/gate.h"
#include"inifile.h"
#include"logisticsdata.h"
#include "campaign_shell.h"
#include"mechbayscreen.h"
#include"cmponent.h"
#include"unitprofile.h"	// EQUIP-ADD-UI-NAME-1 (S3): equipmentAddUiTextForStringId
#include"platform_windows.h"
#include "../res/strings.res.h"
#include"logisticsdialog.h"
#include "logisticserrors.h"
#include "Platform/StackAllocation.hpp"
#include"gamesound.h"
#include "../GameOS/gameos/vulkan_legacy_shape_island.h"

// Interactive cheat gate
// The launcher writes these into launcher_env.json, which main() applies after static initialization, so they
// are read at first use rather than in a namespace-scope initializer.
static bool cheatInfiniteMoney() { const bool on = mc2::rules::campaignToggle("@infinite-money", mc2::gate::get<"MC2_CHEAT_INFINITE_MONEY">()); return on; }
#include"chatwindow.h"
#include"multplyr.h"
#include"prefs.h"
#include"../GuiRuntime/GuiRuntime.h"
#include "mc2fmt.h"
#include "mc2str.h"
#include "component_rules.h"
#include "campaign_choices.h"
#include "../mclib/campaign_mod_catalogue.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include <filesystem>
#include "mechlab_loc_layout.h"
#include "canon_variants.h"
#include "logistics_ui_guards.h"
#include "utils/mc2log.h"
#include "vfs.h"
#include <sstream>
#include "package_chassis.h"
#include "../Gates/render_options.h"
#include "../GameOS/gameos/input_capture_policy.h"

namespace ml = mc2::mechlab_loc;
// The weapon's real range as numbers, "min - max" in game units (MC2X shows e.g. "20 - 280"): its range class's span from
// gamesys.fit [WeaponRanges], read again when other content is mounted: the last mission's bands may be another campaign's.
#include "weapon_ranges.h"
#include "mission_init_caps.h"
#include "paths.h"
extern float WeaponRanges[NUM_WEAPON_RANGE_TYPES][2];
static void readMountedWeaponBands()
{
	static uint64_t readGen = ~0ull;
	const uint64_t gen = mc2::vfs::generation();
	if (readGen == gen) return;
	readGen = gen;
	FullPathFileName path;
	path.init(missionPath, "gamesys", ".fit");
	FitIniFile file;
	if (file.open(path) != NO_ERR || file.seekBlock("WeaponRanges") != NO_ERR) return;
	const std::pair<const char*, int> bands[] = {{"Short", WEAPON_RANGE_SHORT}, {"Medium", WEAPON_RANGE_MEDIUM}, {"Long", WEAPON_RANGE_LONG}};
	for (const auto& [name, band] : bands)
	{
		float span[2] = {mc2::caps::kUnsetSpan, mc2::caps::kUnsetSpan};
		const bool readOk = file.readIdFloatArray(name, span, 2) == NO_ERR;
		if (!mc2::caps::weaponSpanLoaded(readOk, span)) continue;
		WeaponRanges[band][0] = span[0];
		WeaponRanges[band][1] = span[1];
	}
}
static std::string weaponRangeNumbers(int rangeType, int masterId)
{
	if (rangeType < WEAPON_RANGE_SHORT || rangeType > WEAPON_RANGE_LONG) return {};
	readMountedWeaponBands();
	float lo = 0.0f, hi = 0.0f;
	weaponBandWindow(masterId, rangeType, lo, hi);   // the band's window, or the Advanced rules' per-class reach for this weapon
	return std::format("{:.0f} - {:.0f}", lo, hi);
}
static bool isPackageChassis(const LogisticsVariant* v) { return v && v->getChassis() && v->getChassis()->getPackage(); }
// GAMEPLAY-10 slice 3: Sarna reference table (read-only; never assigns a loadout).
static const mc2canon::CanonTable* canonTableOnce()
{
	static uint64_t builtGen = ~0ull;
	static std::optional<mc2canon::CanonTable> table;
	const uint64_t gen = mc2::vfs::generation();
	if (builtGen != gen)
	{
		builtGen = gen;
		table.reset();
		File f;
		if (fileExists("data/defs/ui/canon_variants.txt") && f.open("data/defs/ui/canon_variants.txt") == NO_ERR)
		{
			std::string text(f.fileSize(), '\0');
			if (!text.empty()) f.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size()));
			std::istringstream in(text);
			table = mc2canon::readCanonTable(in);
			f.close();
		}
		if (!table) MC2_LOG(Ui, Warn, "canon_variants: table missing or invalid; no canon entries");
	}
	return table ? &*table : nullptr;
}
static std::vector<std::string> canonStockNames;   // this lab visit's stock variant names for the chassis
static std::string canonStem;
static std::string canonReadout;                   // empty = nothing to show
static std::vector<std::string> canonOnlyLabels;   // labels appended to the dropdown (readout only)
static void setCanonReadoutFor(std::string_view label)
{
	canonReadout.clear();
	const mc2canon::CanonTable* t = canonTableOnce();
	if (!t || canonStem.empty()) return;
	if (auto hit = mc2canon::findCanon(*t, canonStem, label)) canonReadout = mc2canon::readoutText(*hit);
}
static std::string dropRefusal;
static float dropRefusalTime = 0.f;
static bool dragCancelled = false;
static bool escapeUsedByDrag = false;
static void showDropRefusal(std::string_view reason)
{
	// A held stepper asks again every frame: the log names a refusal once per showing.
	if ( dropRefusalTime <= 0.f || dropRefusal != reason )
		MC2_LOG(Ui, Info, "mechlab: refused: {}", reason);
	dropRefusal = reason;
	dropRefusalTime = 3.5f;
}
static void showComponentRefusal(const LogisticsVariant* variant, const LogisticsComponent* component, int why)
{
	if ( why == COMPONENT_TOO_HOT && variant && component )
		showDropRefusal( std::format( "Too hot: this 'Mech can cool {}, needs {}.", variant->getMaxHeat(), variant->getHeat() + component->getHeat() ) );
	else
		showDropRefusal( mc2::components::placementRefusal( why ) );
}
static bool vanillaStockCampaign()
{
	if ( !LogisticsData::instance || !PlayerFrontEnd::activeModId().empty() )
		return false;
	mc2::choices::Campaign campaign;
	campaign.addons = mc2::mods::catalogue( "mods" );
	campaign.base.ai = mc2::rules::newCampaignDefaults( true ).ai;
	for ( const char* id : { "bt2018_mechs", "mw5-vehicles", "mw5_mechs" } )
		if ( std::error_code ec; std::filesystem::exists( std::filesystem::path( "mods" ) / id / "mod.json", ec ) )
			campaign.autoPacks.emplace_back( id );
	return mc2::choices::isVanilla( campaign, LogisticsData::instance->rules() );
}
static int stripWeaponsKeepingElectronics( LogisticsVariant* variant )
{
	int removed = 0;
	for ( bool progress = true; progress; )
	{
		progress = false;
		long ids[128], xs[128], ys[128], count = 128;
		if ( variant->getComponentsWithLocation( count, ids, xs, ys ) != 0 ) break;
		for ( long i = count - 1; i >= 0; --i )
		{
			LogisticsComponent* c = LogisticsData::instance->getComponent( static_cast<int>( ids[i] ) ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
			if ( !c || c->getType() == COMPONENT_FORM_BULK || c->isElectronics() ) continue;
			if ( variant->removeComponent( xs[i], ys[i] ).has_value() ) { ++removed; progress = true; }
		}
	}
	return removed;
}

MechLabScreen* MechLabScreen::s_instance = nullptr;
namespace {
bool previewPaused = false;
int previewHeld = -1;
float previewHoldTime = 0.f;
// Legacy canvas coordinates, shared by drawing and input; 20 above the preview floor and 8 in from its edge: clear of the frame line and of COST OF CHANGES.
int previewButton(const SimpleCamera& camera)
{
	const float x = userInput->getMouseX() - (camera.bounds[0] + 8.f);
	const float y = userInput->getMouseY() - (camera.bounds[3] - 34.f);
	const int column = static_cast<int>(x);
	return x >= 0.f && x < 86.f && y >= 0.f && y < 14.f && column % 30 < 26 ? column / 30 : -1;
}
void drawPreviewControls(const SimpleCamera& camera, bool enabled)
{
	float sx, sy, ox, oy;
	aObject::getCanvasTransform(sx, sy, ox, oy);
	for (int i = 0; i < 3; ++i)
	{
		const float x = (camera.bounds[0] + 8.f + i * 30.f) * sx + ox;
		const float y = (camera.bounds[3] - 34.f) * sy + oy;
		const unsigned color = enabled ? 0xffffb04a : 0xff805830;
		mc2::chrome::button({x, y, 26.f * sx, 14.f * sy},
			{enabled && previewButton(camera) == i, enabled && previewHeld == i, !enabled});
		if (i == 1 && !previewPaused)
		{
			GuiRuntime::DrawUiRect(x + 9.f * sx, y + 3.f * sy, 3.f * sx, 8.f * sy, color, true);
			GuiRuntime::DrawUiRect(x + 15.f * sx, y + 3.f * sy, 3.f * sx, 8.f * sy, color, true);
		}
		else
		{
			const float tip = i == 0 ? 8.f : 18.f, base = i == 0 ? 17.f : 9.f;
			GuiRuntime::DrawUiTriangleVerts(x + tip * sx, y + 7.f * sy,
				x + base * sx, y + 3.f * sy, x + base * sx, y + 11.f * sy, color);
		}
	}
}
}

std::unique_ptr<LogisticsVariantDialog> MechLabScreen::saveDlg = nullptr;
std::unique_ptr<LogisticsAcceptVariantDialog> MechLabScreen::acceptDlg = nullptr;

MechLabScreen::MechLabScreen(  ) 
{
	status = RUNNING;
	pVariant = nullptr;
	helpTextArrayID = 14;
	pCurComponent = nullptr;
	gosASSERT( !s_instance );
	s_instance = this;
	pDragComponent = nullptr;
	pSelectedComponent = nullptr;
	selI = -1;
	selJ = -1;

	countDownTime = .5;
	curCount = 0.0;
	previousAmount = 0;

	oldCBillsAmount  =0;

	oldHeat = 0;
	heatTime = 0;

	oldArmor = 0;
	newArmor = 0;
	armorTime = 0;
	bDragLeft = 0;

	selRect = nullptr;

}

//-------------------------------------------------------------------------------------------------

MechLabScreen::~MechLabScreen()
{
	s_instance = nullptr;

	if (saveDlg)
	{
		saveDlg.reset();
		saveDlg = nullptr;
	}

	if (acceptDlg)
	{
		acceptDlg.reset();
		acceptDlg = nullptr;
	}

	variantList.destroy();
	mechList.destroy();

	componentListBox.destroy();
}

int MechLabScreen::init( FitIniFile& file )
{
	if ( saveDlg )// already initialized
		return 0;	// not a failure: the reload path still re-enters the screen

	ComponentListItem::init( file );

	setLayoutNeeds( { "mcl_mc.fit", 56, 23, 9, 0, 17, false } ); // stock element counts; see LayoutNeeds
	LogisticsScreen::init( file, "Static", "Text", "Rect", "Button" );
	defsHelpTextKey = "game.mcl_mc.text.help_text";

	// A mod's reduced mcl_mc.fit is padded with ID -1 buttons; the lab dereferences these three unchecked.
	for ( long id : std::initializer_list<long>{ COMPONENT_FORM_WEAPON_BALLISTIC, MB_MSG_ADD, MB_MSG_REMOVE } )
	{
		if ( !getButton( id ) )
			return -1;
	}

	// The stock list is x 548 (231 wide); the defs overlay may or may not have narrowed it, so place it absolutely.
	componentListBox.init( 548 + ml::kDx, rects[2].top(), 231 - ml::kDx, rects[2].height() );

	componentListBox.setHighlightFX( -1 ); // want to do this by hand.
	
	FitIniFile saveFile;
	FullPathFileName path;
	path.init( artPath, "MCL_SV", ".fit" );

	if ( NO_ERR != saveFile.open( path ) )
	{
		Assert( 0, 0, "couldn't open MCL_SV.fit" );
		saveDlg.reset();
		acceptDlg.reset();
		return -1;
	}

	FitIniFile acceptFile;
	path.init( artPath, "mcl_sv_acceptchanges", ".fit" );

	if ( NO_ERR != acceptFile.open( path ) )
	{
		Assert( 0, 0, "couldn't open MCL_SV.fit" );
		saveDlg.reset();
		acceptDlg.reset();
		return -1;
	}

	saveDlg = std::make_unique_for_overwrite<LogisticsVariantDialog>();
	acceptDlg = std::make_unique_for_overwrite<LogisticsAcceptVariantDialog>();

	saveDlg->init( saveFile );
	saveFile.close();
	acceptDlg->init( acceptFile );
	acceptFile.close();


	payloadIcon.init( &file, "PayloadUnit" );	  

	char blockName[64];
	for ( int i = 0; i < MECH_LAB_ATTRIBUTE_METER_COUNT; i++ )
	{
		mc2::fmt::to_buf(blockName, "AttributeMeter{:d}", mc2::fmt::as_i32(i));
		attributeMeters[i].init( &file, blockName );
	}

	for (int i= 0; i < buttonCount; i++ )
	{
		switch( buttons[i].getID() )
		{
			case	COMPONENT_FORM_WEAPON_ENERGY:
			case	COMPONENT_FORM_WEAPON_BALLISTIC:
			case	COMPONENT_FORM_WEAPON_MISSILE:
			case	COMPONENT_FORM_JUMPJET:
				break;

			default:
				{
				buttons[i].setMessageOnRelease();
				buttons[i].setPressFX(LOG_CLICKONBUTTON );
				}

				
		}	
	}

	file.seekBlock( "ComboBox0" );
	long xLoc, yLoc;
	file.readIdLong( "XLocation", xLoc );
	file.readIdLong( "YLocation", yLoc );
	char fileName[256];
	file.readIdString( "FileName", fileName, 255 );

	path.init( artPath, fileName, ".fit" );

	FitIniFile comboFile;

	if ( NO_ERR != comboFile.open( path ) )
	{
		char errorStr[255];
		mc2::fmt::to_buf(errorStr, "couldn't open file {}", mc2::fmt::safe(static_cast<const char*>(path)));
		Assert( 0, 0, errorStr );
		return -1; // Assert is compiled out in release: do not read the unopened file
	}


	variantList.init( &comboFile, "VariantComboBox" );
	variantList.setReadOnly( true );
	variantList.ListBox().setOrange(true);
	variantList.setParent( this );
	variantList.setHelpID( IDS_HELP_MC_VARIANT_DROP_DOWN_LIST_BOX );
	mechList.init(&comboFile, "VariantComboBox");
	mechList.setReadOnly(true);
	mechList.ListBox().setOrange(true);
	mechList.move(0, -25);
	path.init(artPath, "mcl_mc_3", ".tga");
	locationFrame.setTexture(path);
	locationFrame.setColor(0xffffffff);

	// Grid drawing, selection and drag conversion consume these same rects.
	for (int i = 7; i <= 11; ++i) {
		rects[i].moveTo(ml::kAreaX + (i - 7) * ml::kCellW / 2, 364);
		rects[i].resize(ml::kCellW, LogisticsComponent::YICON_FACTOR);
	}
	rects[6].moveTo(321 + ml::kDx, 409);
	rects[6].resize(2 * ml::kCellW, 64);
	rects[13].moveTo(ml::kAreaX, 130);
	rects[13].resize(316, 344);
	rects[12].moveTo(27, 495);
	rects[12].resize(182, 30);
	payloadIcon.resize(ml::kCellW, LogisticsComponent::YICON_FACTOR);
	mechCamera.init(ml::kPreview.x, ml::kPreview.y,
		ml::kPreview.x + ml::kPreview.w, ml::kPreview.y + ml::kPreview.h);
	MC2_LOG(Ui, Info, "mechlab: layout={}", mc2::options::current().mechLabLocations ? "EXPERIMENTAL" : "CLASSIC");
	textObjects[11].moveTo(240, 488);
	textObjects[12].moveTo(240, 506);
	textObjects[4].moveTo(27, 497);
	textObjects[4].resize(100, 23);
	textObjects[5].moveTo(130, 497);
	// Legacy FIT indices differ from the generated page's Static20/Static32.
	for (int i : {21, 33}) {
		statics[i].moveTo(217, i == 21 ? 490 : 508);
		statics[i].resize(13, 15);
		statics[i].setUVs(i == 21 ? 0.f : 108.f, i == 21 ? 221.f : 230.f,
			i == 21 ? 20.f : 128.f, i == 21 ? 245.f : 254.f);
	}

	for ( long id : { COMPONENT_FORM_WEAPON_ENERGY, COMPONENT_FORM_WEAPON_BALLISTIC, COMPONENT_FORM_WEAPON_MISSILE, COMPONENT_FORM_JUMPJET } )
	{
		if ( aButton* pButton = getButton( id ) )
		{
			pButton->setPressFX( LOG_VIDEOBUTTONS );
			pButton->setHighlightFX( LOG_DIGITALHIGHLIGHT );
		}
	}


	
	// initialize the selection rectangles
	for (int i = 0; i < 5; i++ )
	{
		for ( int j = 0; j < 2; j++ )
		{
			mc2::fmt::to_buf(fileName, "mcl_mc_{:d}by{:d}_selection.tga", mc2::fmt::as_i32(j+1), mc2::fmt::as_i32(i+1));
			path.init( artPath, fileName, ".tga" );

			if ( fileExists( path ) )
			{
				selRects[j][i].setTexture( path );
				selRects[j][i].resize( (j+1) * ml::kCellW, (i+1) * LogisticsComponent::YICON_FACTOR );
				// now need to set the UV's
				selRects[j][i].setUVs( 0, 0, (j+1) * 48, (i+1) * 32 );
			}

		}
	}

	path.init( artPath, "mcl_mc_jumpjets_selection", ".tga" );
	selJumpJetRect.setTexture( path );
	selJumpJetRect.resize( 2 * ml::kCellW, 2 * LogisticsComponent::YICON_FACTOR );
	// now need to set the UV's
	selJumpJetRect.setUVs( 0, 0, 96, 64 );

	return true;
}

namespace { void locResetViewState(); }   // MECHLAB-LOC-1: defined with the location view below

void MechLabScreen::begin()
{
	fixedElectronics_ = vanillaStockCampaign();
	pInspectedComponent = pSelectedComponent = pDragComponent = pCurComponent = nullptr;  // the last visit's parts may be gone with the catalog
	locResetViewState();
	dropRefusalTime = 0.f;
	canonReadout.clear();
	canonOnlyLabels.clear();
	canonStockNames.clear();
	canonStem.clear();
	dragCancelled = false;
	escapeUsedByDrag = false;
	previewPaused = false;
	previewHeld = -1;
	componentCount = 0;
	bSaveDlg = 0;
	bLayoutConfirm = false;
	pendingLocationView = false;
	status = RUNNING;
	mechList.ListBox().removeAllItems(true);
	labMechs.clear();
	for (auto& mech : LogisticsData::instance->getInventory()) {
		if (mech->getVariant()->getChassis()->isVehicle()) continue;
		labMechs.push_back(mech);
		mechList.AddItem(mech->getChassisDisplayName().c_str(), 0xffc66600);
		if (mech == LogisticsData::instance->getMechToModify()) mechList.SelectItem(static_cast<long>(labMechs.size()-1));
	}
	bDragLeft= 0;
	bErrorDlg = 0;

	// begin() on a lab that already holds a working copy (Return to Game from the Main Menu) resumes that edit: its original
	// cost and undo history stay, or the price of the refit would read zero and UNDO would be gone.
	const bool resumed = pVariant != nullptr;
	if ( !pVariant ) // if we are coming directly from the main menu
	{
		// getMechToModify() can return null when no mech is selected (e.g. forced
		// begin() from the soak check-screens harness before logistics is staged).
		// Bail out early rather than null-deref â€” caller should have guarded first.
		LogisticsMech* mechToMod = LogisticsData::instance
		                           ? LogisticsData::instance->getMechToModify()
		                           : nullptr;
		if ( !mechToMod )
		{
			status = DONE;
			return;
		}
		pVariant = mechToMod->getVariant();
		pVariant->materializeElectronics();

		variantList.ListBox().removeAllItems(true);

		int maxCount = 0;
		LogisticsVariant** pVar = nullptr;
		int addedCount = 0;
		bool ownListed = false;

		LogisticsData::instance->getChassisVariants( pVariant->getChassis(),pVar, maxCount );
		if ( maxCount )
		{
			maxCount ++;
			pVar = static_cast<LogisticsVariant**>(MC2_STACK_ALLOC( maxCount* sizeof (LogisticsVariant*) ));
			LogisticsData::instance->getChassisVariants( pVariant->getChassis(),pVar, maxCount );

			for ( int i = 0; i < maxCount; i++ )
			{
				canonStockNames.push_back( pVar[i]->getName() );
				// The mech's own variant is always offered, even when some of its parts are not for sale yet (owner 12-03:
				// a Razorback Prime missing from its own list crashed the lab).
				const bool own = mc2::str::iequals( pVar[i]->getName(), pVariant->getName() );
				// A chassis's stock Prime loadout is its starter design: never locked by what the campaign sells (owner 12-03).
				const bool prime = pVar[i]->isDesignerMech() && pVar[i]->getName().find( "Prime" ) != std::string::npos;
				if ( own || prime || pVar[i]->allComponentsAvailable() ||
					( !pVar[i]->isDesignerMech() && LogisticsData::instance->rules().weaponSupply &&
					  pVar[i]->allComponentsAvailable( true ) && LogisticsData::instance->settleWeaponSupply( pVar[i], false ) ) )
				{
					variantList.AddItem( pVar[i]->getName().c_str(), rects[1].getColor() );
					if ( own )
					{
						variantList.SelectItem( addedCount );   // its row in the list, not its index among all variants
						variantList.EditBox().setEntry( pVar[i]->getName() );
						ownListed = true;
					}

					addedCount++;
				}
			}

		}
		if ( !ownListed ) // a design of the player's own, or a mech we don't have access to yet
		{
			variantList.AddItem( pVariant->getName().c_str(), rects[1].getColor() );
			variantList.SelectItem( addedCount );   // the row just added, after any listed stock variants
			variantList.EditBox().setEntry(pVariant->getName() );

		}
		


		

		// OWNER-FB-1220: canon-only (reference) rows carry no loadout, so picking one did nothing; the dropdown lists only
		// variants that load (stock + saved designs). The Sarna readout still shows for the selected stock row.
		if ( !isPackageChassis( pVariant ) )
		{
			canonStem = mc2::str::file_stem( pVariant->getFileName() );
			setCanonReadoutFor( pVariant->getName() );
		}

		// no changes, set cost to 0
		textObjects[5].setText( "0" );
	}
	

	if ( pVariant )
	{
		// MC2_ENGINE_XL: size the XL-engine components' footprint + heat to this
		// mech's weight class (runs for every bay entry incl. Modify Mech, not just
		// the main-menu path). Base XL: Light 2x1/h8, Medium 3x1/h12, Heavy 2x2/h16,
		// Assault 3x2/h20. Clan XL: 1x1/2x1/2x1/3x1. All placement/render sites read
		// getComponentWidth/Height, so this one hook drives the whole UI.
		if ( pVariant->getChassis() && LogisticsData::instance )
		{
			float tons = pVariant->getChassis()->getMaxWeight();
			int cls = ( tons <= 35 ) ? 0 : ( tons <= 55 ) ? 1 : ( tons <= 75 ) ? 2 : 3;
			// Footprints stay <=2 wide: the mech grid + selRects[2][5] only support
			// 2-wide components (a 3-wide index reads past selRects into
			// selJumpJetRect -> engine shows the JJ ghost). Cells: Light2 Med3
			// Heavy4 Assault6 (base); 1/2/2/3 (clan).
			static const std::array<int, 4> baseW = { 2, 1, 2, 2 };  // L  M  H  A
			static const std::array<int, 4> baseH = { 1, 3, 2, 3 };  // 2  3  4  6 cells
			static const std::array<int, 4> clanW = { 1, 2, 2, 1 };
			static const std::array<int, 4> clanH = { 1, 1, 1, 3 };  // 1  2  2  3 cells
			static const std::array<float, 4> heatByCls = { 8.0f, 12.0f, 16.0f, 20.0f };
			LogisticsComponent* xl  = LogisticsData::instance->getComponent( 2 ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
			LogisticsComponent* cxl = LogisticsData::instance->getComponent( 3 ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
			if ( xl )  xl->setEngineProfile( baseW[cls], baseH[cls], heatByCls[cls] );
			if ( cxl ) cxl->setEngineProfile( clanW[cls], clanH[cls], heatByCls[cls] );
		}

		textObjects[3].setText( pVariant->getChassisDisplayName().c_str() );
		if ( !resumed )
			originalCost = pVariant->getCost();


		const std::string mechArtBase = std::string( artPath ) + "MCL_MC_" + mc2::str::file_stem( pVariant->getFileName() );
		std::string path = mechArtBase + "_B.tga";
		CharLower( path.data() );

		for ( int i = 51; i < 54; i++ )
			statics[i].setTexture( path.c_str() );

		path = mechArtBase + "_A.tga";
		CharLower( path.data() );

		statics[50].setTexture( path.c_str() );

		// MECHLAB-3D-1: pose the real model; a chassis with no model keeps the silhouette statics.
		mechCamera.setMech( mc2::str::file_stem( pVariant->getFileName() ).c_str(), prefs.baseColor, prefs.highlightColor, prefs.highlightColor );
		if ( mechCamera.hasObject() && pVariant->getChassis() )
			mechCamera.setScale( pVariant->getChassis()->getScale() );
		if ( mechCamera.hasObject() )
			mechCamera.setFramedPose( 0.9f, -35.f, 15.f );	// front three-quarter, 90% of the panel height


		for ( int i = COMPONENT_FORM_WEAPON_ENERGY; i <= COMPONENT_FORM_JUMPJET; ++i )
		{
			aButton* pButton = getButton( i );
			if ( pButton )
			{
				pButton->press( 0 );
			}
		}
		componentListBox.removeAllItems( 0 );

		componentListBox.setType( COMPONENT_FORM_WEAPON_BALLISTIC, -1, -1 );
		if ( aButton* pBallistic = getButton( COMPONENT_FORM_WEAPON_BALLISTIC ) )
			pBallistic->press( true );

		updateDiagram();

		if ( -1 == selectFirstDiagramComponent() )
			selectFirstLBComponent();

		oldCBillsAmount = 0;
	}

	// init CBills
	char text[32];
	{
		const std::string money = mc2::shell::grouped( std::to_string( LogisticsData::instance->getCBills() ) ) + " ";
		mc2::fmt::to_buf(text, "{}", money.c_str());
	}
	textObjects[1].setText( text );
	setDefsElementText( "game.mcl_mc.text.cbills_text", text );


	varName = variantList.EditBox().entry();
	if ( !resumed ) enteredVarName = varName;	// a resumed lab keeps the variant it first opened with
	if ( !resumed )
		undoHistory.reset( snapshot() );	// UNDO goes back to this state at most
	addPreview = AddPreview{};

	if ( pVariant->getChassis()->jumpJetsAllowed() )
	{
		statics[54].showGUIWindow( true );
	}
	else
		statics[54].showGUIWindow( false );



	// MECHLAB-LOC-1: a loadout that changed on load because the chassis layout moved on is reported once, on the first lab entry.
	{
		const std::vector<LogisticsData::LayoutNote> notes = LogisticsData::instance->takeLayoutNotes();
		if ( !notes.empty() )
		{
			std::string msg = "Mech layouts changed.";
			for ( const LogisticsData::LayoutNote& n : notes )
			{
				if ( !n.replacedWith.empty() )
				{
					msg += " " + n.name + " no longer exists and was replaced by " + n.replacedWith + ".";
					continue;
				}
				msg += " " + n.name + ":";
				for ( const LogisticsVariant::DroppedComponent& d : n.report.dropped )
					msg += " removed 1 x " + d.name + ",";
				if ( n.report.moved > 0 )
					msg += " " + std::to_string( n.report.moved ) + " moved,";
				msg.back() = '.';
				if ( n.refund > 0 )
					msg += " " + std::to_string( n.refund ) + " C-bills refunded.";
			}
			static const bool s_soakCheck = mc2::gate::get<"MC2_SOAK_CHECK_SCREENS">();
			if ( s_soakCheck )   // the soak walk must not be blocked by a modal
				mc2::fmt::print_err( "[LOADOUT_MIGRATE] report-skipped-soak\n" );
			else
			{
				LogisticsOneButtonDialog::instance()->setText( msg.c_str() );
				LogisticsOneButtonDialog::instance()->begin();
				bErrorDlg = true;
				mc2::fmt::print_err( "[LOADOUT_MIGRATE] report-shown\n" );
			}
		}
	}
}
void MechLabScreen::end()
{
	locResetViewState();
	mechCamera.setMech( nullptr );
	undoHistory.clear();
	addPreview = AddPreview{};
	pVariant = nullptr;
}
void MechLabScreen::update()
{
	dropRefusalTime = std::max(0.f, dropRefusalTime - frameLength);
	if (userInput->getMouseLeftButtonState() != MC2_MOUSE_DOWN) dragCancelled = false;
	// Headless proof hook (MC2_SOAK_CHECK_SCREENS walk): open the SAVE VARIANT
	// dialog once on the first mech lab update so the -5 capture shows it.
	{
		static const bool s_soakCheck = mc2::gate::get<"MC2_SOAK_CHECK_SCREENS">();
		static bool s_dlgFired = false;
		if ( s_soakCheck && !s_dlgFired && !bSaveDlg && saveDlg )
		{
			s_dlgFired = true;
			pCurDialog = saveDlg.get();
			pCurDialog->begin();
			pCurDialog->getEnterAnim().end();	// settled pose: the -5 capture only sees 5 frames
			bSaveDlg = true;
		}
	}
	// Mirror the legacy weapon-info / mech-name / cost / heat+armor-limit text
	// objects into the defs page each frame (they're set across many branches of
	// setComponent/update*, and the defs page suppresses the legacy textObjects).
	// textObjects[N] <-> MechLabTextEntryN <-> the defs key below.
	static const struct { int idx; const char* key; } s_textDefsMap[] = {
		{  5, "game.mcl_mc.text.cost_of_changes_readout" },
		{  6, "game.mcl_mc.text.weapon_info_header" },
		{  7, "game.mcl_mc.text.weapon_info_range_readout" },
		{  8, "game.mcl_mc.text.weapon_info_damage_readout" },
		{  9, "game.mcl_mc.text.weapon_info_recycle_readout" },
		{ 10, "game.mcl_mc.text.weapon_info_heat_readout" },
		{ 11, "game.mcl_mc.text.armor_limit_readout" },
		{ 12, "game.mcl_mc.text.heat_limit_readout" },
		{ 13, "game.mcl_mc.text.weapon_info_ammo_text_readout" },
		{ 15, "game.mcl_mc.text.jump_jet_heat_readout" },
	};
	for ( const auto& m : s_textDefsMap )
		if ( m.idx < textCount )
			setDefsElementText( m.key, textObjects[m.idx].textString() );

	// Swap the weapon-info ICON set to match the selected component type, the way
	// the legacy code toggled statics[] in setComponent()/showJumpJetItems(). The
	// defs page suppresses those legacy statics and renders its own icon elements
	// on top, so drive their visibility here. One icon set per type (no overlap):
	//   weapon  -> range / damage / recycle / heat (+ ammo unless unlimited)
	//   jump jet-> jump-range / jump-jet-heat
	//   heat sink-> heat-sink
	//   armor (bulk)-> armor
	{
		const int  t        = pCurComponent ? pCurComponent->getType() : -1;
		const bool isJump   = ( t == COMPONENT_FORM_JUMPJET );
		const bool isHeat   = ( t == COMPONENT_FORM_HEATSINK );
		const bool isArmor  = ( t == COMPONENT_FORM_BULK );
		const bool isWeapon = ( pCurComponent && pCurComponent->isWeapon() );   // sensors, ECM, probes and engines are not weapons (#57)

		setDefsElementVisible( "game.mcl_mc.image.icon_for_weapon_range", isWeapon );
		setDefsElementVisible( "game.mcl_mc.image.icon_for_damage", isWeapon );
		setDefsElementVisible( "game.mcl_mc.image.icon_for_recycle_rate", isWeapon );
		setDefsElementVisible( "game.mcl_mc.image.icon_for_weapon_heat", isWeapon );
		setDefsElementVisible(
			"game.mcl_mc.image.icon_for_ammo_this_one_won_t_show_up_if_infinite_ammo_is_on_in_options",
			isWeapon && !useUnlimitedAmmo );
		setDefsElementVisible(
			"game.mcl_mc.image.icon_for_jump_range_use_only_when_jump_jets_are_selected", isJump );
		setDefsElementVisible(
			"game.mcl_mc.image.icon_for_jump_jet_heat_use_only_when_jump_jets_are_selected", isJump );
		setDefsElementVisible(
			"game.mcl_mc.image.icon_for_heat_sink_heat_use_only_when_heat_sink_is_selected", isHeat );
		setDefsElementVisible(
			"game.mcl_mc.image.icon_for_armor_use_only_when_armor_is_selected", isArmor );
	}

	// The hidden fit advances in mechCamera.update(); a modal (or a paused status) must not leave it unfinished.
	if ( mechCamera.fitting() && ( bSaveDlg || bErrorDlg || bLayoutConfirm || !pVariant || status != RUNNING ) )
		mechCamera.update();

	if ( bLayoutConfirm )
	{
		LogisticsOKDialog::instance()->update();
		if ( LogisticsOKDialog::instance()->isDone() )
		{
			bLayoutConfirm = false;
			if ( LogisticsOKDialog::instance()->getStatus() == YES )
				applyLocationView( pendingLocationView );
		}
		return;
	}

	if ( bSaveDlg )
	{
		pCurDialog->update();

		if ( pCurDialog->isDone() )
		{
			if ( pCurDialog->getStatus() == YES )
			{
				const auto accepted = LogisticsData::instance->acceptMechModifications( pCurDialog->getFileName().c_str() );
				pCurDialog->end();
				bSaveDlg = 0;
				if ( accepted )
					status = UP;
				else
				{	// keep the lab open with the edits intact and say why nothing was saved
					LogisticsOneButtonDialog::instance()->setText( accepted.error() );
					LogisticsOneButtonDialog::instance()->begin();
					bErrorDlg = true;
				}
			}
			else if ( pCurDialog->getStatus() == NO )
			{
				bSaveDlg = 0;
				pCurDialog->end();
			}
		}

		return;
	}
	else if ( bErrorDlg )
	{
		LogisticsOneButtonDialog::instance()->update();
		if ( LogisticsOneButtonDialog::instance()->isDone() )
			bErrorDlg = 0;

		return;
	}

	if ( !pVariant || status != RUNNING )
		return;

	if ( userInput->ctrl() && gos_GetKeyStatus( KEY_Z ) == KEY_PRESSED && !pDragComponent )	// the press edge: a held key is one step
		undoEdit();

	// Release edge, as every other screen: the press that cancels a component drag must not also leave the lab.
	if ( pDragComponent && userInput->getKeyDown( KEY_ESCAPE ) )
		escapeUsedByDrag = true;
	const bool escapeReleased = gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED;
	if ( escapeUsedByDrag && !escapeReleased && !userInput->getKeyDown( KEY_ESCAPE ) )
		escapeUsedByDrag = false;	// the release went to another window (Alt+Tab): the next Escape is a fresh one
	if ( escapeReleased && ( variantList.collapse() | mechList.collapse() ) )
		return;	// an open list takes this Escape; the refit stays
	if ( escapeReleased && escapeUsedByDrag )
		escapeUsedByDrag = false;
	else if ( escapeReleased && !pDragComponent )
	{
		handleMessage( 0, MB_MSG_PREV );
		return;
	}

	
	const int previewHit = mechCamera.hasObject() && !pDragComponent ? previewButton(mechCamera) : -1;
	const bool previewDown = userInput->getMouseLeftButtonState() == MC2_MOUSE_DOWN;
	static bool previewWasDown = false;
	if (previewDown && !previewWasDown && previewHit >= 0)
	{
		previewHeld = previewHit;
		previewHoldTime = 0.f;
		if (previewHeld == 1) previewPaused = !previewPaused;
		else mechCamera.rotateBy(previewHeld == 0 ? -15.f : 15.f);
	}
	const bool previewOwnsInput = previewHeld >= 0;
	if (previewDown && previewHeld != 1 && previewHeld >= 0 && previewHit == previewHeld)
	{
		previewHoldTime += std::clamp(frameLength, 0.f, 0.1f);
		if (previewHoldTime > 0.3f)
			mechCamera.rotateBy((previewHeld == 0 ? -60.f : 60.f) * std::clamp(frameLength, 0.f, 0.1f));
	}
	if (!previewDown || pDragComponent) previewHeld = -1;
	previewWasDown = previewDown;
	mechCamera.setTurntablePaused(previewPaused || previewOwnsInput || pDragComponent != nullptr);
	mechCamera.update();

	int oldSel = componentListBox.GetSelectedItem(); // need to check this before we update the list box

	for (auto & attributeMeter : attributeMeters)
		attributeMeter.update();


	// STRIP ARMOR / MAX ARMOR / STRIP WEAPONS belong to the location view (owner 11-28 lab mockup); the classic diagram keeps the stock page.
	for ( const char* key : { "game.mcl_mc.button.strip_armor_button", "game.mcl_mc.button.max_armor_button", "game.mcl_mc.button.strip_weapons_button" } )
	{
		setDefsElementVisible( key, false );
		setDefsElementDisabled( key, true );
	}
	for (const char* key : {"game.mcl_mc.button.add_component_button", "game.mcl_mc.button.remove_component_button", "game.mcl_mc.image.mcl_mc_3", "game.mcl_mc.image.for_remove_arrow"})
		setDefsElementVisible(key, !locationViewActive());
	// A reduced mod layout may lack a category's legacy button: its defs tab then takes no click.
	for ( const auto& [key, id] : { std::pair{ "game.mcl_mc.button.energy_tab", long( COMPONENT_FORM_WEAPON_ENERGY ) },
			std::pair{ "game.mcl_mc.button.ballistic_tab", long( COMPONENT_FORM_WEAPON_BALLISTIC ) },
			std::pair{ "game.mcl_mc.button.missile_tab", long( COMPONENT_FORM_WEAPON_MISSILE ) },
			std::pair{ "game.mcl_mc.button.heat_and_jump_jet_tab", long( COMPONENT_FORM_JUMPJET ) } } )
		setDefsElementDisabled( key, !getButton( id ) );
	// UNDO and RESET: one defs pair per layout (a mod's mcl_mc.fit may lack them: Ctrl+Z still works).
	for (const bool inLocationView : {false, true})
		for (const char* what : {"undo", "reset"})
		{
			const std::string key = std::format("game.mcl_mc.button.{}{}_button", what, inLocationView ? "_loc" : "");
			setDefsElementVisible(key, inLocationView == locationViewActive());
			setDefsElementDisabled(key, what[0] == 'u' && !undoHistory.canUndo());
		}
	// Both layouts pick the mech from the same dropdown (owner 12-03); it stands where the chassis name was.
	setDefsElementVisible("game.mcl_mc.text.mech_name", false);
	{
		mechList.update();
		const int selected = static_cast<int>(mechList.GetSelectedItem());
		if (selected >= 0 && selected < static_cast<int>(labMechs.size()) && labMechs[selected] != LogisticsData::instance->getMechToModify()) {
			auto original = LogisticsData::instance->getVariant(varName.c_str());
			if (pVariant && (!original || !(original->get() == *pVariant) || !mc2::str::iequals(varName, enteredVarName))) {
				for (std::size_t i = 0; i < labMechs.size(); ++i)
					if (labMechs[i] == LogisticsData::instance->getMechToModify()) mechList.SelectItem(static_cast<long>(i));
				handleMessage(0, MB_MSG_NEXT); // Existing accept/cancel flow keeps edits on cancellation.
				return;
			}
			if (LogisticsData::instance->setMechToModify(labMechs[selected])) { pVariant = nullptr; begin(); return; }
		}
		if (locationViewActive() && !mechList.pointInside(userInput->getMouseX(), userInput->getMouseY()) && userInput->isLeftClick())
			for (int i = 0; i < 5; ++i) if (ml::actionRect(i).contains(static_cast<float>(userInput->getMouseX()), static_cast<float>(userInput->getMouseY()))) {
				const int id = ml::actionId(i);
				aButton* pButton = getButton(id);
				if (i >= 2 || (pButton && pButton->isEnabled())) handleMessage(0,id);
			}
	}
	if ( !MPlayer || !ChatWindow::instance()->pointInside(userInput->getMouseX(), userInput->getMouseY()) )
		LogisticsScreen::update();
	if ( status != RUNNING || !pVariant )
		return;   // ACCEPT/CANCEL just ended the edit: the working copy is gone

	const int keyHalf = layoutKeyActivation(!bLayoutConfirm && !bSaveDlg && !bErrorDlg && !pDragComponent && previewHeld < 0);
	if (keyHalf >= 0)
		setLocationView(keyHalf == 0);
	else if (!previewOwnsInput && !variantList.pointInside(userInput->getMouseX(), userInput->getMouseY()) && !pDragComponent && pVariant && userInput->isLeftClick() &&
		mc2::chrome::layout.contains(static_cast<float>(userInput->getMouseX()), static_cast<float>(userInput->getMouseY())))
		setLocationView(static_cast<float>(userInput->getMouseX()) < mc2::chrome::half(1).x);
	if (!previewOwnsInput && (pDragComponent || (!variantList.pointInside(userInput->getMouseX(), userInput->getMouseY())
		&& !mechList.pointInside(userInput->getMouseX(), userInput->getMouseY()))))
	{
		if (locationViewActive()) updateLocationInput();
		else {
			if ( userInput->isLeftClick() && rects[13].pointInside(userInput->getMouseX(), userInput->getMouseY()) )
				pInspectedComponent = nullptr;
			updateDiagramInput();
		}
	}


	variantList.update();

	if ( pVariant && status == RUNNING && !helpTextID ) // electronics help texts: hover the slot rect
	{
		long x, y;
		getMouseDiagramCoords( x, y );
		if ( x == -3 )
		{
			long realX, realY;
			LogisticsComponent* pc = pVariant->getCompAtLocation( x, y, realX, realY ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
			if ( pc )
				helpTextID = IDS_HELP_COMP0 + pc->getID();
		}
	}

	// hack, in case the variant list sets the helpID
	if ( ::helpTextID )
	{
		// EQUIP-ADD-UI-NAME-1 (S3): ADD-filled component help ids have no
		// string-table entry; resolve from the def. Miss -> stock path.
		const char* addHelpText = equipmentAddUiTextForStringId( ::helpTextID );
		if ( addHelpText )
			textObjects[helpTextArrayID].setText( addHelpText );
		else
			textObjects[helpTextArrayID].setText( helpTextID );
	}

	// see if the variant changed
	const std::string tmp = variantList.EditBox().entry();
	if ( !mc2::str::iequals( varName, tmp ) )
	{
		pInspectedComponent = nullptr;
		swapVariant();
	}

	

	if ( status != RUNNING ) // can change after button updates
		return;

	// update the list box
	if ( userInput->isLeftClick() && componentListBox.pointInside(userInput->getMouseX(), userInput->getMouseY()) )
		pInspectedComponent = nullptr;
	componentListBox.update();
	int newSel = componentListBox.GetSelectedItem();

	if ( oldSel != newSel && !pDragComponent )
	{
		if ( newSel != -1 )
		{
			pSelectedComponent = nullptr;
			selI = selJ = -1;
		}
		else
		{
			bool bFound = 0;
			for ( int i = 0; i < componentListBox.GetItemCount(); i++ )
			{
				if ( componentListBox.GetItem( i )->getState() != aListItem::DISABLED
					&& !canAddComponent( (static_cast<ComponentListItem*>(componentListBox.GetItem( i )))->getComponent() ) )
				{
					bFound = 1;
					break;
				}
			
			}
			if ( !bFound )
				selectFirstDiagramComponent();
		}
	}

	if ( pInspectedComponent ) { pSelectedComponent = nullptr; selI = selJ = -1; }
	bool bNoDelete = !canRemoveComponent( pSelectedComponent );


	if ( pSelectedComponent  )
	{
		setComponent( pSelectedComponent );
		if ( bNoDelete || (selI == -1 && selJ == -1) )
			getButton( MB_MSG_REMOVE )->disable( 1 );
		else
			getButton( MB_MSG_REMOVE )->disable( 0 );
		getButton( MB_MSG_ADD )->disable( 1 );
	}
	else
	{
		LogisticsComponent* pComp = pInspectedComponent ? pInspectedComponent : componentListBox.getComponent();
		if ( pComp )
		{
			setComponent( pComp );
			getButton( MB_MSG_ADD )->disable( canAddComponent( pComp ) != 0 );
			getButton( MB_MSG_REMOVE )->disable( 1 );
		}
		else
			getButton( MB_MSG_REMOVE )->disable( 1 );

	}

	long color = 0xffffffff;
	
	float newCost = pVariant->getCost();

	// figure out change
	float costChange = newCost - originalCost;

	if ( curCount && curCount + frameLength < countDownTime  )
	{
		curCount += frameLength;
		float curAmount = previousAmount - (curCount/countDownTime * previousAmount); 
		costChange += curAmount;
		color = 0xffa21600;
		if ( curAmount > 0 )
			color = 0xffc8e100;
	}

	updateHeatMeter();
	updateArmorMeter();
	
	char text[64];
	{
		const std::string change = mc2::shell::grouped( std::format( "{:.0f}", costChange ) ) + " ";
		mc2::fmt::to_buf(text, "{}", change.c_str());
	}
	textObjects[5].setText( text );
	textObjects[5].setColor( color );

	if ( !pDragComponent )
		undoHistory.observe( snapshot() );	// whatever changed the working copy this frame is one step
	updateAddPreview();
	if ( addPreview.on )
	{
		mc2::fmt::to_buf(text, "{:d}>{:d}/{:d}", mc2::fmt::as_i32(pVariant->getHeat()), mc2::fmt::as_i32(addPreview.heat), mc2::fmt::as_i32(addPreview.maxHeat));
		textObjects[12].setText( text );
		if ( addPreview.armor != pVariant->getArmor() )
		{
			mc2::fmt::to_buf(text, "{:d}>{:d}/{:d}", mc2::fmt::as_i32(pVariant->getArmor()), mc2::fmt::as_i32(addPreview.armor), mc2::fmt::as_i32(pVariant->getMaxArmor()));
			textObjects[11].setText( text );
		}
	}

	if ( MPlayer && ChatWindow::instance() )
		ChatWindow::instance()->update();




}

void MechLabScreen::updateDiagramInput()
{
	auto refuseRemoval = [this]() {
		showDropRefusal("Not enough cooling: remove weapons first.");
		soundSystem->playDigitalSample( LOG_WRONGBUTTON );
	};
	// Focus cancellation is not a drop; return a removed component to its slot.
	if (pDragComponent && (gos_GetKeyStatus(KEY_LMOUSE) == KEY_FREE ||
		userInput->isRightClick() || userInput->getKeyDown(KEY_ESCAPE))) {
		if (mc2::components::restoreGridDrag(bDragLeft, false, false, true)) {
			putBack(pDragComponent, selI, selJ);
			pSelectedComponent = pDragComponent;
		}
		pDragComponent = nullptr;
		bDragLeft = false;
		dragCancelled = true;
		updateDiagram();
		return;
	}
	if (dragCancelled) return;
	long mouseX = userInput->getMouseX();
	long mouseY = userInput->getMouseY();


	if ( rects[13].pointInside(mouseX, mouseY) ||
		input::capture::startsWidgetDrag(userInput->isLeftDrag(),
			rects[13].pointInside(userInput->getMouseDragX(), userInput->getMouseDragY())) )
	{
		long x, y, x2, y2;
		getMouseDiagramCoords( x, y );	
		
		if ( x != -2 )
		{
			// now offset by size of the component
			if ( pDragComponent )
			{
				long screenX, screenY;
				diagramToScreen( x, y, screenX, screenY );

				x -= pDragComponent->getComponentWidth()/2;
				y -= pDragComponent->getComponentHeight()/2;

				if ( mouseX - screenX > ml::kCellW/2
					&& pDragComponent->getComponentWidth()/2)
				{
					x += 1;
				}	
			}

			x = std::max<decltype(x)>(x, 0);

			if ( x >= pVariant->getComponentAreaWidth() - 1 ) 
				x = pVariant->getComponentAreaWidth() - 1;

			y = std::max<decltype(y)>(y, 0);

			if ( y >= pVariant->getComponentAreaHeight() - 1 )
				y = pVariant->getComponentAreaHeight() - 1;

			
			if ( pDragComponent )
			{
				x2 = x + pDragComponent->getComponentWidth();
				y2 = y + pDragComponent->getComponentHeight();	

				if ( x2 > pVariant->getComponentAreaWidth() )
				{
					x = pVariant->getComponentAreaWidth() - pDragComponent->getComponentWidth();
					x2 = pVariant->getComponentAreaWidth();
				}

				if ( y2 > pVariant->getComponentAreaHeight() )
				{
					y = pVariant->getComponentAreaHeight() - pDragComponent->getComponentHeight();
					y2 = pVariant->getComponentAreaHeight();
				}
			}
			else
			{
				x2 = x + 1;
				y2 = y + 1;
			}
		
			long tmpX, tmpY;

			diagramToScreen( x, y, tmpX, tmpY );			

			// update outline rect
			if ( selRect )
				selRect->moveTo( tmpX, tmpY );			


			// highlight text if appropriate
			LogisticsComponent* pComp = pVariant->getCompAtLocation(x, y, tmpX, tmpY ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
			if ( pComp )
			{
				long compX, compY, compX2, compY2;
				diagramToScreen( tmpX, tmpY, compX, compY );
				diagramToScreen( tmpX + pComp->getComponentWidth(), tmpY + pComp->getComponentHeight(), compX2, compY2 );
				if ( (compX <= userInput->getMouseX() && compX2 >= userInput->getMouseX()
					&& compY <= userInput->getMouseY() && compY2 >= userInput->getMouseY())
					|| tmpX == -2 )
				{
					::helpTextID = IDS_HELP_COMP0 + pComp->getID();
				}
			}
		}
		else if ( selRect )
		{
			selRect->moveTo( rects[6].left() + rects[6].width()/2 - selRect->width()/2,
							rects[6].top() + rects[6].height()/2 - selRect->height()/2);
		}
		// check for jump jet hot text
		if ( x == -2 && y == -2 )
		{
			long tmpX, tmpY;
			LogisticsComponent* pComp = pVariant->getCompAtLocation(x, y, tmpX, tmpY ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
			if ( pComp )
			{
				long compX, compY, compX2, compY2;
				diagramToScreen( tmpX, tmpY, compX, compY );
				diagramToScreen( tmpX + pComp->getComponentWidth(), tmpY + pComp->getComponentHeight(), compX2, compY2 );
				if ( (compX <= userInput->getMouseX() && compX2 >= userInput->getMouseX()
					&& compY <= userInput->getMouseY() && compY2 >= userInput->getMouseY())
					|| tmpX == -2 )
				{
					::helpTextID = IDS_HELP_COMP0 + pComp->getID();
				}
			}
		}
		

		if ( pDragComponent )
		{
			if (NO_ERR == pVariant->canAddComponent( pDragComponent, x, y )
				&& x != -1 && y != -1 )
			{
					selRect->setColor( 0xff40ff80 );
			}
			else
				selRect->setColor( 0xffff0000 );			
		}			
		else if ( input::capture::startsWidgetDrag(userInput->isLeftDrag(),
			rects[13].pointInside(userInput->getMouseDragX(), userInput->getMouseDragY())) )
		{
			long i, j;
			getMouseDiagramCoords(userInput->getMouseDragX(), userInput->getMouseDragY(), i, j);

			if ( i != -1 && j != -1 )
			{
				long rx = -1, ry = -1;
				LogisticsComponent* pComp = pVariant->getCompAtLocation(i, j, rx, ry ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
				if ( pComp && !fixedPart( pComp ) )
				{
					selI = rx;
					selJ = ry;
					if ( canRemoveComponent( pComp ) )
					{
						componentListBox.SelectItem( -1 );
						beginDrag( pComp );
						pSelectedComponent = pComp;
						bDragLeft = true;
						removeComponent( i, j );
						setComponent( pComp );
						updateDiagram();
					}
					else
						refuseRemoval();
				}
				else if ( !pComp )
				{
					selI = rx;
					selJ = ry;
					pSelectedComponent = nullptr;
				}
			}

		}
		else if ( userInput->isLeftDoubleClick() )
		{
			long tmpI, tmpJ;
			getMouseDiagramCoords( tmpI, tmpJ );

			if ( tmpI != -1 && tmpJ != -1 )
			{
				long rx = -1, ry = -1;
				LogisticsComponent* pComp = pVariant->getCompAtLocation(tmpI, tmpJ, rx, ry ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
				if ( pComp && !fixedPart( pComp ) )
				{
					selI = rx;
					selJ = ry;
					if ( canRemoveComponent( pComp ) )
					{
						removeComponent( selI, selJ );
						componentListBox.SelectItem( -1 );
						if ( -1 == selectFirstDiagramComponent() )
							selectFirstLBComponent();				
					}
					else
						refuseRemoval();
				}
				else if ( !pComp )
				{
					selI = rx;
					selJ = ry;
				}
			}
		
		}
		else if ( userInput->isLeftClick() )
		{
			long tmpI, tmpJ;
			getMouseDiagramCoords( tmpI, tmpJ );

			if ( tmpI != -1 && tmpJ != -1 )
			{
				long rx = -1, ry = -1;
				LogisticsComponent* pComp = pVariant->getCompAtLocation(tmpI, tmpJ, rx, ry ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
				if ( pComp && !fixedPart( pComp ) )
				{
					selI = rx;
					selJ = ry;
					pSelectedComponent = pComp;
					setComponent( pComp );
					soundSystem->playDigitalSample( LOG_SELECT );
					componentListBox.SelectItem( -1 );
				}
				else if ( !pComp )
				{
					selI = rx;
					selJ = ry;
				}
			}
		}		
	}

	if ( userInput->leftMouseReleased() && pDragComponent )
			endDrag();


}
// True when the variant carries jump jets (they live at the (-2,-2) slot sentinel).
static bool installedJumpJets( LogisticsVariant* variant )
{
	long realX, realY;
	return variant->getCompAtLocation( -2, -2, realX, realY ).has_value();
}

void MechLabScreen::render(int xOffset, int yOffset)
{

	if ( !xOffset && !yOffset )
	{
		if ( !MPlayer && !LogisticsData::instance->isSingleMission() && LogisticsData::instance->newWeaponsAvailable() )
		{
			soundSystem->playBettySample( BETTY_NEW_WEAPONS );
			LogisticsData::instance->setNewWeaponsAcknowledged();
		}
	}


	
	// Legacy->display scale for the text bridge (crisp TTF on the component list +
	// variant dropdown, matching the data/defs UI layer).
	// UI-ASPECT-ANCHOR-1: canvas-aware transform (scale + pad origin).
	float tbSx = 1.f, tbSy = 1.f, tbOx = 0.f, tbOy = 0.f;
	aObject::getCanvasTransform( tbSx, tbSy, tbOx, tbOy );

	// DEFS-LIST-ICONS-1: full GUI bridge (not just text) so each component row's
	// icon quad reaches the ImGui layer instead of being buried under the defs
	// page (text-only AVAILABLE COMPONENTS rows with icon-sized gaps). Bridged
	// edge rows also clip to the list box (DEFS-LIST-CLIP-1).
	aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
	aObject::beginTextBridge( tbSx, tbSy, 1.3f, tbOx, tbOy );
	componentListBox.move( xOffset, yOffset );
	componentListBox.render();
	componentListBox.move( -xOffset, -yOffset );
	aObject::endTextBridge();
	aObject::endGuiBridge();




	// DEFS-METER-BRIDGE-1: stat bars on the ImGui layer (raw gos draws are
	// buried under the defs page).
	aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
	attributeMeters[5].render(xOffset + 176, yOffset + 11);
	attributeMeters[6].render(xOffset + 176, yOffset + 22);
	aObject::endGuiBridge();

	if ( !xOffset && !yOffset )
	{
		if ( mechCamera.hasObject() )
		{
			mechCamera.setPreviewOffscreen( true );
			mechCamera.render();
			mechCamera.drawPreviewToPanel(
				mechCamera.bounds[0] * tbSx + tbOx, mechCamera.bounds[1] * tbSy + tbOy,
				(mechCamera.bounds[2] - mechCamera.bounds[0]) * tbSx,
				(mechCamera.bounds[3] - mechCamera.bounds[1]) * tbSy );
		}
	}

	for (int i : {3, 6, 7, 8, 9, 10, 13, 15, 16}) textObjects[i].showGUIWindow(false);
	// Bounded by the FIT's StaticCount (56 in the shipped mcl_mc.fit); statics[55] is the heat icon the update path shows.
	for (int i : {16, 22, 23, 24, 26, 29, 30, 31, 34, 47, 48, 49, 50, 51, 52, 53, 54, 55})
		if (i < staticCount) statics[i].showGUIWindow(false);
	LogisticsScreen::render(xOffset, yOffset );
	// #58: the jump-jet slot stays visible while empty (the legacy outline static is hidden above), drawn where the hit rect and the installed jets are.
	if ( pVariant && mc2::mechlab_rows::showEmptyJumpJetSlot( locationViewActive(), pVariant->getChassis()->jumpJetsAllowed(), installedJumpJets( pVariant ) ) )
	{
		const float l = rects[6].left(), t = rects[6].top(), w = rects[6].width(), h = rects[6].height();
		const std::uint32_t c = 0xff5a7a96;
		auto edge = [&](float x, float y, float ew, float eh) {
			GuiRuntime::DrawUiRect((x + xOffset) * tbSx + tbOx, (y + yOffset) * tbSy + tbOy, ew * tbSx, eh * tbSy, c, true);
		};
		edge(l, t, w, 1); edge(l, t + h - 1, w, 1); edge(l, t, 1, h); edge(l + w - 1, t, 1, h);
	}
	if ( locationViewActive() )
	{
		mc2::logistics_blank::blankRects( mc2::logistics_blank::kLab, tbSx, tbSy, tbOx, tbOy, xOffset, yOffset );
		// The blank over the old readouts reaches into the armor and heat bars: they are drawn again on top, whole.
		aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
		attributeMeters[5].render(xOffset + 176, yOffset + 11);
		attributeMeters[6].render(xOffset + 176, yOffset + 22);
		aObject::endGuiBridge();
	}
	if (pCurComponent) {
		const float infoX = locationViewActive() ? 430.f : 245.f;
		const float infoW = locationViewActive() ? 170.f : 110.f;
		const float iconX = locationViewActive() ? 357.f : 195.f;
		const float iconW = locationViewActive() ? 68.f : 44.f;
		const float scale = std::min(iconW / (pCurComponent->getComponentWidth() * 48.f),
			64.f / (pCurComponent->getComponentHeight() * 32.f));
		headerIcon.resize(pCurComponent->getComponentWidth() * 48.f * scale,
			pCurComponent->getComponentHeight() * 32.f * scale);
		headerIcon.moveTo(iconX + xOffset, 60 + yOffset);
		aObject::beginGuiBridge(tbSx, tbSy, tbOx, tbOy);
		headerIcon.render();
		aObject::endGuiBridge();
		auto line = [&](float y, std::string_view value, std::uint32_t color) {
			GuiRuntime::DrawUiText((infoX + xOffset) * tbSx + tbOx, (y + yOffset) * tbSy + tbOy,
				infoW * tbSx, 12 * tbSy, value.data(), locationViewActive() ? 0xffc66600 : color, static_cast<int>(10 * tbSy), 0, "");
		};
		char value[96];
		line(60, pCurComponent->getName(), 0xffe8eef4);
		mc2::fmt::to_buf(value, "Cost {}", mc2::shell::grouped( std::to_string( pCurComponent->getCost() ) ).c_str());
		line(76, value, 0xffffd060);
		if (pCurComponent->getType() == COMPONENT_FORM_HEATSINK)
			mc2::fmt::to_buf(value, "Cooling +{:.1f}", pCurComponent->getDamage());
		else if (!mc2::mechlab_rows::showsHeatDamageLine(pCurComponent->getType()))
			value[0] = '\0';   // sensors, ECM, probes and engines carry no weapon statistics (#57)
		else
			mc2::fmt::to_buf(value, "Heat {:.1f}  Damage {:.1f}", pCurComponent->getHeat(), pCurComponent->getDamage());
		line(92, value, 0xffe8eef4);
		// LogisticsComponent::range is never loaded (garbage); the CSV carries only short/medium/long
		mc2::fmt::to_buf(value, "Range {} ({})  Cycle {:.1f}s", mc2::mechlab_rows::rangeClassLabel(pCurComponent->getRangeType()),weaponRangeNumbers(pCurComponent->getRangeType(), pCurComponent->getID()), pCurComponent->getRecycleTime());
		line(112, ( pCurComponent->getType() == COMPONENT_FORM_HEATSINK || !pCurComponent->isWeapon() ) ? "" : value, 0xffa0c8e0);
		auto meter = [&](float x, float y, float fraction, std::uint32_t color) {
			x += infoX;
			const float width = (infoW - 5) * .5f;
			GuiRuntime::DrawUiRect((x + xOffset) * tbSx + tbOx, (y + yOffset) * tbSy + tbOy,
				width * tbSx, 2 * tbSy, 0xff25323e, true);
			GuiRuntime::DrawUiRect((x + xOffset) * tbSx + tbOx, (y + yOffset) * tbSy + tbOy,
				width * tbSx * std::clamp(fraction, 0.f, 1.f), 2 * tbSy, color, true);
		};
		meter(0, 106, pCurComponent->getHeat() / LogisticsComponent::MAX_HEAT, 0xffff6040);
		meter((infoW + 5) * .5f, 106, pCurComponent->getDamage() / LogisticsComponent::MAX_DAMAGE, 0xff80c8ff);
		if (pCurComponent->isWeapon())
			meter(0, 127,(std::min<int>(pCurComponent->getRangeType(), 2) + 1) / 3.f, 0xff80c8ff);
	}

	if ( MPlayer && ChatWindow::instance() )
		ChatWindow::instance()->render(xOffset, yOffset);

	const bool locOn = locationViewActive();
	const bool gridBridge = mechCamera.hasObject() || locOn || isPackageChassis(pVariant);
	if ( gridBridge )
		aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );

	// figure where components go
	if ( pVariant && !locOn )
	{
		int width = pVariant->getComponentAreaWidth();
		long minX = rects[7 + 6 - std::clamp<int>(width, 1, 6)].left();
		long maxY = rects[7].bottom();
		long minY = maxY - pVariant->getComponentAreaHeight() * LogisticsComponent::YICON_FACTOR;
		// draw little component slots
		
		long x = minX;
		long y = minY;
		for ( int j = 0; j < pVariant->getComponentAreaHeight(); j++ )
		{
			x = minX;
			for ( int i = 0; i < pVariant->getComponentAreaWidth(); i++ )
			{
				// 3D mech behind: the cell is only an outline so the mech reads through the grid.
				if ( gridBridge )
				{
					const GUI_RECT cell = { x + xOffset, y + yOffset, static_cast<long>(x + xOffset + payloadIcon.width() - 1), static_cast<long>(y + yOffset + payloadIcon.height() - 1) };
					drawEmptyRect( cell, 0xb0d0d8e0, 0xb0d0d8e0 );
				}
				else
					payloadIcon.render( x + xOffset, y + yOffset );
				x += payloadIcon.width();	
			}

			y += payloadIcon.height();
		}
		
	}
	
	



	for (int i = 0; i < componentCount && !locOn; i++ )
		componentIcons[i].render(xOffset, yOffset);

	// Selection and drag outlines share storage; only the drag owns it while held.
	if ( pSelectedComponent && pVariant && !pDragComponent && !locOn )
	{
		long i = selI;
		long j = selJ;
		pVariant->getComponentLocation( pSelectedComponent, i, j );

		if ( i != -1 && j != -1 )
		{
			aObject* tmpRect = nullptr;

			if ( pSelectedComponent->getType() == COMPONENT_FORM_JUMPJET )
			{
				tmpRect = &selJumpJetRect;
				selJumpJetRect.moveTo( rects[6].left() + xOffset, rects[6].top() + yOffset );
			}

			else
			{
				long left, right;
				diagramToScreen( i, j, left, right );
				{
					int sw = std::clamp(pSelectedComponent->getComponentWidth(), 1, 2);
					int sh = std::clamp(pSelectedComponent->getComponentHeight(), 1, 5);
					tmpRect = &selRects[sw-1][sh-1];   // clamp: selRects is [2][5]
				}
				tmpRect->moveTo( left + xOffset, right + yOffset );
			}
			
		
			if ( !pDragComponent && tmpRect )
			{
				tmpRect->setColor( 0xffffffff );
				tmpRect->render();
			}


		}
		else
			pSelectedComponent = nullptr;
	}

	if ( pVariant )
		drawLocationView( tbSx, tbSy, tbOx, tbOy, xOffset, yOffset );
	if ( gridBridge )
		aObject::endGuiBridge();
	if (!xOffset && !yOffset && mechCamera.hasObject())
		drawPreviewControls(mechCamera, !bSaveDlg && !bErrorDlg && !bLayoutConfirm && !pDragComponent && status == RUNNING);
    // The F9 animation window is an ImGui window and would sit above the legacy save/error dialogs.
    if (!xOffset && !yOffset && !bSaveDlg && !bErrorDlg && !bLayoutConfirm) mechCamera.drawAnimationPanel();

	aObject::beginTextBridge( tbSx, tbSy, 1.3f, tbOx, tbOy );
	// Back the expanded list in both views, including stock chassis.
	if (variantList.ListBox().isShowing()) {
		auto& list = variantList.ListBox();
		mc2::chrome::panel({(list.globalX() + xOffset) * tbSx + tbOx,
			(list.globalY() + yOffset) * tbSy + tbOy, list.width() * tbSx, list.height() * tbSy});
	}
	if (!bSaveDlg) {
		variantList.move( xOffset, yOffset );
		variantList.render();
		variantList.move( -xOffset, -yOffset );
		if (mechList.ListBox().isShowing()) {
			auto& list = mechList.ListBox();
			mc2::chrome::panel({list.globalX()*tbSx+tbOx, list.globalY()*tbSy+tbOy, list.width()*tbSx, list.height()*tbSy});
		}
		mechList.move(xOffset,yOffset); mechList.render(); mechList.move(-xOffset,-yOffset);
	}
	aObject::endTextBridge();

	if ( pDragComponent )
	{
		// Always composite above the defs page, including without a 3D preview.
		aObject::beginGuiBridge( tbSx, tbSy, tbOx, tbOy );
		dragIcon.moveTo( userInput->getMouseX() - dragIcon.width() / 2, 
			userInput->getMouseY() - dragIcon.height() / 2 );
		dragIcon.render();

		const GUI_RECT footprint = {static_cast<long>(dragIcon.left()), static_cast<long>(dragIcon.top()),
			static_cast<long>(dragIcon.right()), static_cast<long>(dragIcon.bottom())};
		drawEmptyRect(footprint, 0xffffffff, 0xffffffff);
		if (!locOn && rects[13].pointInside(userInput->getMouseX(), userInput->getMouseY()))
		{
			const GUI_RECT target = {static_cast<long>(selRect->left()), static_cast<long>(selRect->top()),
				static_cast<long>(selRect->right()), static_cast<long>(selRect->bottom())};
			drawEmptyRect(target, selRect->getColor(), selRect->getColor());
		}
		aObject::endGuiBridge();
	}
	const ml::Rect notice = ml::noticeRect();
	if (dropRefusalTime > 0.f || !canonReadout.empty())
	{
		const bool refusing = dropRefusalTime > 0.f;
		mc2::chrome::panel({notice.x * tbSx + tbOx, notice.y * tbSy + tbOy, notice.w * tbSx, notice.h * tbSy});
		GuiRuntime::DrawUiText((notice.x + 5.f) * tbSx + tbOx, (notice.y + 6.f) * tbSy + tbOy,
			(notice.w - 10.f) * tbSx, 40.f * tbSy, refusing ? dropRefusal.c_str() : canonReadout.c_str(),
			refusing ? 0xffffc060 : 0xff8fb0c0, static_cast<int>(16.f * tbSy), 0, "");
	}


	if ( bSaveDlg )
	{
		pCurDialog->render( );
		return;
	}

	else if ( bErrorDlg )
	{
		LogisticsOneButtonDialog::instance()->render();
	}
	else if ( bLayoutConfirm )
	{
		LogisticsOKDialog::instance()->render();
	}








}

void MechLabScreen::updateHeatMeter()
{
	long maxHeat = pVariant->getMaxHeat();
	long curHeat = pVariant->getHeat();
	float fCurHeat = curHeat;

	bool bShowDenom = true;
	
	if ( heatTime )
	{
		if ( heatTime < .6 )
		{
			if ( oldHeat >= curHeat )
			{
				curHeat = oldHeat - (oldHeat - fCurHeat)*heatTime/.6;
				fCurHeat = curHeat;
			}
			else
			{
				curHeat = oldHeat * heatTime/.6;	
				fCurHeat = curHeat; 
			}

			if ( flashHeatRange )
				curHeat = pVariant->getHeat();

			heatTime += frameLength;

		}
		else if ( heatTime > 1.6 || oldHeat >= curHeat )
		{
			heatTime = 0; // done animating;
		}
		else
		{
			float flashTime = heatTime - .6;
			if ( flashTime < .25
				|| ( flashTime > .5 && flashTime < .75 ) )
			{
				
			}
			else
			{
				if ( flashHeatRange )
					bShowDenom = false;
				else
					fCurHeat = oldHeat;		
			}
		
			heatTime += frameLength;
		}
	}

	char text[64];
	if ( bShowDenom )
		mc2::fmt::to_buf(text, "{:d}/{:d}", mc2::fmt::as_i32(curHeat), mc2::fmt::as_i32(maxHeat));
	else
		mc2::fmt::to_buf(text, "{:d}/", mc2::fmt::as_i32(curHeat));

	textObjects[12].setText( text );
	attributeMeters[MECH_LAB_ATTRIBUTE_METER_COUNT-4].setValue( fCurHeat/static_cast<float>(maxHeat) );

}

void MechLabScreen::updateArmorMeter()
{
	long maxarmor = pVariant->getMaxArmor();
	long curarmor = pVariant->getArmor();
	float fCurarmor = curarmor;
	
	if ( armorTime )
	{
		if ( armorTime < .6 )
		{
			if ( oldArmor >= curarmor )
			{
				curarmor = oldArmor - (oldArmor - fCurarmor)*armorTime/.6;
				fCurarmor = curarmor;
			}
			else
			{
				curarmor = oldArmor * armorTime/.6;	
				fCurarmor = curarmor; 
			}
			armorTime += frameLength;

		}
		else if ( armorTime > 1.6 || oldArmor >= curarmor )
		{
			armorTime = 0; // done animating;
		}
		else
		{
			float flashTime = armorTime - .6;
			if ( flashTime < .25
				|| ( flashTime > .5 && flashTime < .75 ) )
			{
				
			}
			else
			{
				fCurarmor = oldArmor;		
			}
		
			armorTime += frameLength;
		}
	}

	char text[64];
	mc2::fmt::to_buf(text, "{:d}/{:d}", mc2::fmt::as_i32(curarmor), mc2::fmt::as_i32(maxarmor));
	textObjects[11].setText( text );
	attributeMeters[MECH_LAB_ATTRIBUTE_METER_COUNT-3].setValue( fCurarmor/static_cast<float>(maxarmor) );

}

void MechLabScreen::swapVariant()
{
	locResetViewState();
	// variant changed
	const std::string previousName = varName;
	varName = variantList.EditBox().entry();

	// GAMEPLAY-10: a canon-only label shows its readout and puts the edit box back; the loadout is never assigned.
	if ( !canonOnlyLabels.empty() && pVariant )
	{
		const mc2canon::CanonTable* t = canonTableOnce();
		if ( t )
		{
			const auto sel = mc2canon::classifySelection( *t, canonStem, varName, canonStockNames );
			if ( !sel.assignVariant && sel.readout )
			{
				canonReadout = sel.readout->label + ": " + mc2canon::readoutText( *sel.readout ) + " (reference only)";
				variantList.EditBox().setEntry( previousName );	// the last real selection, not the draft's retained name
				varName = previousName;
				return;
			}
		}
	}

	LogisticsVariant* pNewVariant = LogisticsData::instance->getVariant( varName.c_str() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
	if ( pVariant && pNewVariant)
	{
		std::string oldName = pVariant->getName();
		*pVariant = *pNewVariant;
		pVariant->materializeElectronics();
		pVariant->setName( oldName );
	}
	if ( pNewVariant ) setCanonReadoutFor( pNewVariant->getName() ); else canonReadout.clear();
	updateDiagram();
	selectFirstDiagramComponent();
}

int	MechLabScreen::handleMessage( unsigned long msg, unsigned long who)
{
	int i;

	if ( msg == aMSG_SELCHANGED )
	{
		pInspectedComponent = nullptr;
		swapVariant(); 
		return 1;
	}
	switch( who )
	{
		case MB_MSG_NEXT: // actuall accept
			{
				if ( !pVariant )
					break; // no variant selected: nothing to accept
				if (!LogisticsData::instance->settleWeaponSupply(pVariant, false)) {
					LogisticsOneButtonDialog::instance()->setText("Weapon supply exhausted. Strip weapons from recovered mechs or wait until the next mission.");
					LogisticsOneButtonDialog::instance()->begin();
					bErrorDlg = true;
					break;
				}
				// make sure we have the money...
				float newCost = pVariant->getCost();
				// figure out change
				float costChange = newCost - originalCost;

				if ( !cheatInfiniteMoney() && costChange > LogisticsData::instance->getCBills() )
				{
					LogisticsOneButtonDialog::instance()->setText( IDS_MC_INSUFFICIENT_CBILLS, IDS_DIALOG_OK,
						IDS_DIALOG_OK );
					LogisticsOneButtonDialog::instance()->begin();
					bErrorDlg = true;
				}
				else
				{				
					// see if it's the same as the current variant...
					LogisticsVariant* pCurVar = LogisticsData::instance->getVariant( varName.c_str() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
					if ( pCurVar && *pCurVar == *pVariant )
					{
						const auto accepted = LogisticsData::instance->acceptMechModificationsUseOldVariant( pCurVar->getName().c_str() );
						if (accepted)
							status = UP;
						else
						{
							LogisticsOneButtonDialog::instance()->setText( accepted.error() );
							LogisticsOneButtonDialog::instance()->begin();
							bErrorDlg = true;
						}
					}
					else
					{	
						if ( pCurVar && !pCurVar->allComponentsAvailable() )
							pCurDialog = acceptDlg.get();
						else if ( pVariant && !pVariant->allComponentsAvailable() )
							pCurDialog = acceptDlg.get();
						else
							pCurDialog = saveDlg.get();
						
						pCurDialog->begin();
						bSaveDlg = true;
					}
				}
			}
			break;
		case MB_MSG_PREV: // actually cancel
			LogisticsData::instance->cancelMechModfications();
			pVariant = nullptr;
			status = UP;
			break;

		case	COMPONENT_FORM_WEAPON_ENERGY:
		case	COMPONENT_FORM_WEAPON_BALLISTIC:
		case	COMPONENT_FORM_WEAPON_MISSILE:
			for ( i = COMPONENT_FORM_WEAPON_ENERGY; i < COMPONENT_FORM_JUMPJET + 1; i++ )
			{
				aButton* pButton = getButton( i );
				if ( pButton )
				{
					pButton->press( 0 );
				}
			}
			if ( aButton* pWho = getButton( who ) )
				pWho->press( 1 );
			componentListBox.setType( who, -1, -1);
			break;
		case	COMPONENT_FORM_JUMPJET:
			for ( i = COMPONENT_FORM_WEAPON_ENERGY; i < COMPONENT_FORM_JUMPJET + 1; i++ )
			{
				aButton* pButton = getButton( i );
				if ( pButton )
				{
					pButton->press( 0 );
				}
			}
			if ( aButton* pWho = getButton( who ) )
				pWho->press( 1 );
			{
				// MC2_ENGINE_XL: surface XL engine components in the equipment tab
				// so they can be installed (they bump speed at mission load).
				componentListBox.setType( COMPONENT_FORM_JUMPJET, COMPONENT_FORM_BULK,
					COMPONENT_FORM_HEATSINK, COMPONENT_FORM_ENGINE );
			}
			break;

		case MB_MSG_ADD:
			{
			long x = -1; 
			long y = -1;
			addComponent( componentListBox.getComponent(), x, y );
			}
			break;

		case MB_MSG_REMOVE:
			if ( pSelectedComponent && !fixedPart( pSelectedComponent ) && (selI != -1 && selJ != -1) )
			{
				removeComponent( selI, selJ );
				pSelectedComponent = nullptr;
				if ( -1 == selectFirstDiagramComponent() )
					selectFirstLBComponent();
			}

			updateDiagram();

			break;

		case MB_MSG_STRIP_ARMOR:
		case MB_MSG_MAX_ARMOR:
		case MB_MSG_STRIP_WEAPONS:
			if ( pVariant && locationViewActive() && !pDragComponent )
			{
				if ( who != MB_MSG_STRIP_WEAPONS && MPlayer )	// same rule as the armor steppers
				{
					showDropRefusal( "Armor editing disabled in multiplayer" );
					break;
				}
				const long heatBefore = pVariant->getHeat();
				const long armorBefore = pVariant->getArmor();
				if ( who == MB_MSG_STRIP_ARMOR ) pVariant->stripArmor();
				else if ( who == MB_MSG_MAX_ARMOR ) pVariant->fillArmor();
				else if ( fixedElectronics_ ) stripWeaponsKeepingElectronics( pVariant );
				else pVariant->stripWeapons();
				pSelectedComponent = nullptr;
				selI = selJ = -1;
				if ( heatBefore != pVariant->getHeat() ) { oldHeat = heatBefore; heatTime = .0001f; }
				if ( armorBefore != pVariant->getArmor() ) { oldArmor = armorBefore; armorTime = .0001f; }
				updateDiagram();
			}
			break;

		case ml::kUndoId:
			undoEdit();
			break;

		case ml::kResetId:
			resetToStock();
			break;

		case MB_MSG_MAINMENU:
			status = MAINMENU;
			break;



	
	}

	return 0;
}

void MechLabScreen::inspectComponent( LogisticsComponent* c )
{
	pInspectedComponent = c;
	if ( c ) showComponentRefusal( pVariant, c, canAddComponent(c) );
}

void	MechLabScreen::setComponent( LogisticsComponent* pComponent, bool bMessageFromLB )
{
	if ( bMessageFromLB && canAddComponent( pComponent ) ) // if they clicked on a disabled item
	{
		showComponentRefusal( pVariant, pComponent, canAddComponent( pComponent ) );
		if ( !locationViewActive() ) // location view keeps it selected: every panel shows why it refuses
		{
			componentListBox.SelectItem( -1 );
			selI = selJ = -1;
			pSelectedComponent = nullptr;
		}

		getButton( MB_MSG_ADD )->disable( true );
	}

	if ( pComponent && pComponent == pCurComponent )
		return;

	pCurComponent = pComponent;

	// ammo doesn't deserve a meter
	attributeMeters[3].showGUIWindow( 0 );

	char text[64];
	if ( pCurComponent )
	{
		FullPathFileName iconPath;
		iconPath.init(artPath, pCurComponent->getIconFileName(), "tga");
		headerIcon.setTexture(iconPath);
		headerIcon.setComponent(*pCurComponent);
		headerIcon.setUVs(0.f, 0.f, pCurComponent->getComponentWidth() * 48.f, pCurComponent->getComponentHeight() * 32.f);
		headerIcon.setColor(0xffffffff);
		textObjects[6].setText( pComponent->getName() );


		// first figure out if this is a jump jet or not
		if ( pCurComponent->getType() == COMPONENT_FORM_JUMPJET )
		{
			showJumpJetItems( 1 );


			// set up jump range
			attributeMeters[4].setValue((static_cast<float>(pVariant->getMaxJumpRange()) * 25.0f) / MAX_JUMP_RANGE );
			mc2::fmt::to_buf(text, "{:d}", mc2::fmt::as_i32(pVariant->getMaxJumpRange() * 25));
			textObjects[7].setText( text );
			textObjects[7].setColor( 0xff005392 );
			rects[16].setHelpID( IDS_HELP_PM_JUMP );

	
			// set up heat
			attributeMeters[7].setValue(pCurComponent->getHeat()/LogisticsComponent::MAX_HEAT);
			attributeMeters[7].showGUIWindow( true );
			
			mc2::fmt::to_buf(text, "{:.1f}", pCurComponent->getHeat());
			textObjects[15].setText( text );
			
			textObjects[8].setText( "" );
			textObjects[9].setText( "" );
			textObjects[10].setText( "" );
			textObjects[13].setText( "" );
			rects[17].setHelpID( IDS_HELP_MC_HEAT_GENERATED );


			attributeMeters[0].showGUIWindow( false );

			rects[18].setHelpID( 0 );
			rects[19].setHelpID( 0 );
			rects[20].setHelpID( 0 );


			

		}
		else if ( pCurComponent->getType() == COMPONENT_FORM_HEATSINK )
		{
			showJumpJetItems( 1 );


			// hide jump range stuff
			attributeMeters[4].showGUIWindow( 0 );
			textObjects[7].showGUIWindow( 0 );
			statics[47].showGUIWindow( 0 );

			textObjects[15].setText( "" );

			// jump range
			statics[48].showGUIWindow( 0 );
			// armor
			statics[49].showGUIWindow( 0 );
			// damage
			statics[30].showGUIWindow( 0 );
			// heat
			statics[55].showGUIWindow( 1 );	


			attributeMeters[7].showGUIWindow( 0 );
	
			// set up heat, negative heat is stored in the damage area of heat sinks, god knows why
			attributeMeters[8].setValue(pCurComponent->getDamage()/LogisticsComponent::MAX_HEAT);
			attributeMeters[8].showGUIWindow( true );
			
			mc2::fmt::to_buf(text, "+{:.1f}", pCurComponent->getDamage());
			textObjects[16].setText( text );
			textObjects[16].showGUIWindow( true );
			
			textObjects[8].setText( "" );
			textObjects[9].setText( "" );
			textObjects[10].setText( "" );
			textObjects[13].setText( "" );

			attributeMeters[0].showGUIWindow( false );

			rects[16].setHelpID( IDS_HELP_MC_HEAT_GENERATED );
			rects[17].setHelpID( 0 );
			rects[18].setHelpID( 0 );
			rects[19].setHelpID( 0 );
			rects[20].setHelpID( 0 );
		}
		else if ( pCurComponent->getType() == COMPONENT_FORM_BULK )
		{	
			showJumpJetItems( 1 );
			
			// jump range
			statics[48].showGUIWindow( 0 );
			// armor
			statics[49].showGUIWindow( 1 );
			// damage
			statics[30].showGUIWindow( 0 );
			
			mc2::fmt::to_buf(text, "{:.1f}", pCurComponent->getDamage());
			textObjects[7].setText( text );
			textObjects[7].setColor( 0xff005392 );
			textObjects[8].setText( "" );
			textObjects[9].setText( "" );
			textObjects[10].setText( "" );
			textObjects[15].setText( "" );

			textObjects[13].setText( "" );
			attributeMeters[7].showGUIWindow( false );

			for( int i = 0; i < 4; i++ )
			{
				attributeMeters[i].showGUIWindow( 0 );
			}

			rects[16].setHelpID( IDS_HELP_MC_ARMOR );
			rects[17].setHelpID( 0 );
			rects[18].setHelpID( 0 );
			rects[19].setHelpID( 0 );
			rects[20].setHelpID( 0 );

		}
		else if ( !pCurComponent->isWeapon() )
		{
			// Engine upgrade, sensors, ECM, probes and every other non-weapon form (#57):
			// show a minimal safe panel and do NOT fall into the weapon branch (which
			// indexes rangeColors[] by getRangeType(), == NO_RANGE(3) for a non-weapon;
			// the hardened STL fast-fails on it and bypasses crashpad).
			showJumpJetItems( 1 );
			attributeMeters[4].showGUIWindow( 0 );
			textObjects[7].setText( "" );
			textObjects[8].setText( "" );
			textObjects[9].setText( "" );
			textObjects[10].setText( "" );
			textObjects[13].setText( "" );
			textObjects[15].setText( "" );
			for ( int i = 0; i < 4; i++ )
				attributeMeters[i].showGUIWindow( 0 );
			attributeMeters[7].showGUIWindow( false );
			rects[16].setHelpID( 0 );
			rects[17].setHelpID( 0 );
			rects[18].setHelpID( 0 );
			rects[19].setHelpID( 0 );
			rects[20].setHelpID( 0 );
		}
		else
		{
			showJumpJetItems( 0 );
			textObjects[7].setText( weaponRangeNumbers( pCurComponent->getRangeType(), pCurComponent->getID() ).c_str() );
			textObjects[7].setColor( mc2::logistics_ui::rangeTextColor( pCurComponent->getRangeType(), 0xff005392 ) );


			attributeMeters[0].showGUIWindow( true );
			attributeMeters[0].setValue(pCurComponent->getDamage()/LogisticsComponent::MAX_DAMAGE);
			mc2::fmt::to_buf(text, "{:.1f}", pCurComponent->getDamage());
			textObjects[8].setText( text );
			
			if ( pCurComponent->getRecycleTime() )
			{
				attributeMeters[1].setValue((10.f/pCurComponent->getRecycleTime())/LogisticsComponent::MAX_RECYCLE);
				mc2::fmt::to_buf(text, "{:.1f}", 10.f/pCurComponent->getRecycleTime());
				textObjects[9].setText( text );
			}
			else
			{
				attributeMeters[1].setValue( 0.f );
				mc2::fmt::to_buf(text, "{:.1f}", 0.f);
				textObjects[9].setText( text );
			}
			

			attributeMeters[2].setValue(pCurComponent->getHeat()/LogisticsComponent::MAX_HEAT);
			mc2::fmt::to_buf(text, "{:.1f}", pCurComponent->getHeat());
			textObjects[10].setText( text );

			attributeMeters[7].showGUIWindow( false );

			if ( !useUnlimitedAmmo )
			{
				mc2::fmt::to_buf(text, "{:d}", mc2::fmt::as_i32(pCurComponent->getAmmo()));
				textObjects[13].setText( text );
				attributeMeters[3].setValue( (static_cast<float>(pCurComponent->getAmmo()))/164.f );
			}
			else
				textObjects[13].setText( "" );

			textObjects[15].setText( "" );

			rects[16].setHelpID( IDS_HELP_MC_RANGE );
			rects[17].setHelpID( IDS_HELP_MC_DAMAGE );
			rects[18].setHelpID( IDS_HELP_MC_FIRE_RATE );
			rects[19].setHelpID( IDS_HELP_MC_HEAT_GENERATED );
			if ( !prefs.useUnlimitedAmmo )
				rects[20].setHelpID( IDS_HELP_MC_AMMO );
			else
				rects[20].setHelpID( 0 );
			
		}
	}
	else
	{
		for ( int i = 7; i < 11; i++ )
		{
			textObjects[i].setText( "" );
		}

		textObjects[13].setText( "" );

		for (int i = 0; i < 5; i++ )
		{
			attributeMeters[i].setValue( 0 );
			attributeMeters[i].showGUIWindow( 0 );
		}
	}
}

void MechLabScreen::showJumpJetItems( bool bShow )
{
		// show jump jet stuff
		statics[47].showGUIWindow( bShow );
		statics[48].showGUIWindow( bShow );
		statics[49].showGUIWindow( 0 );
		attributeMeters[4].showGUIWindow( bShow );
		attributeMeters[0].showGUIWindow( 1 );
		statics[30].showGUIWindow( !bShow ); // damage

		textObjects[7].showGUIWindow( 1 );

		// hide all heat sink stuff, regardless of who
		attributeMeters[8].showGUIWindow( 0 );
		textObjects[16].showGUIWindow( 0 );
		statics[55].showGUIWindow( 0 );
		
		// turn off weapon stuff
		for ( int i = 31; i < 35; i++ )
		{
			statics[i].showGUIWindow( !bShow );
		}

		// but not the heat one!
		statics[33].showGUIWindow( true );

		// turn off ammo thing if appropriate
		if (!useUnlimitedAmmo && !bShow)
		{
			statics[34].showGUIWindow( 1 );
			attributeMeters[3].showGUIWindow( 1 );
		}
		else
		{
			statics[34].showGUIWindow( 0 );
			attributeMeters[3].showGUIWindow( 0 );
		}

		// weapon stuff
		for ( int i = 1; i <= 2; ++i )
		{
			attributeMeters[i].showGUIWindow( !bShow );
		}
}

int MechLabScreen::canAddComponent( LogisticsComponent* pComponent )
{
	if ( !pVariant )
		return 0;
	if ( fixedPart( pComponent ) )
		return ADD_COMPONENT_FAILED;

	long i = -1;
	long j = -1;
	int retVal = pVariant->canAddComponent( pComponent, i, j );

	return retVal;
}


int MechLabScreen::addComponent( LogisticsComponent* pComponent, long& x, long& y, int panel )
{
	if ( !pComponent )
		return -1;
	if ( fixedPart( pComponent ) )
		return ADD_COMPONENT_FAILED;
	if (!LogisticsData::instance->canAddWeapon(pComponent)) {
		LogisticsOneButtonDialog::instance()->setText("Weapon supply exhausted. Strip weapons from recovered mechs or wait until the next mission.");
		LogisticsOneButtonDialog::instance()->begin();
		bErrorDlg = true;
		return ADD_COMPONENT_FAILED;
	}

	int retVal = -1;

	if ( pComponent->getHeat() || pComponent->getType() == COMPONENT_FORM_HEATSINK )
	{
		oldHeat = pVariant->getHeat();
		if ( pComponent->getType() == COMPONENT_FORM_HEATSINK )
		{
			oldHeat -= 1;
			flashHeatRange = true;
		}
		else
			flashHeatRange = false;
		heatTime = .0001f;
	}
	else if ( pComponent->getType() == COMPONENT_FORM_BULK )
	{
		oldArmor = pVariant->getArmor();
		armorTime = .0001f;
	}
	
	if ( pComponent )
		retVal = panel >= 0 && !isPackageChassis(pVariant) ? pVariant->addComponentAtLocation(pComponent,x,y,panel) : pVariant->addComponent(pComponent,x,y);

	// Every entry (drop, double-click, Add button) says why it was refused.
	if ( retVal != NO_ERR )
		showComponentRefusal( pVariant, pComponent, retVal );
	MC2_LOG(Ui, Info, "mechlab: part added id={} name={} result={}", pComponent->getID(), pComponent->getName(), retVal);

	updateDiagram();

	return retVal;

}

int MechLabScreen::putBack( LogisticsComponent* pComponent, long& x, long& y, int panel )
{
	if ( !pComponent || !pVariant )
		return -1;
	const int retVal = pVariant->putBack( pComponent, x, y, panel >= 0 && !isPackageChassis(pVariant) ? panel : -1 ) ? NO_ERR : ADD_COMPONENT_FAILED;
	MC2_LOG(Ui, Info, "mechlab: part put back id={} name={} result={}", pComponent->getID(), pComponent->getName(), retVal);
	updateDiagram();
	return retVal;
}

void MechLabScreen::beginDrag( LogisticsComponent* pComponent )
{
	pInspectedComponent = nullptr;
	if ( !pDragComponent && !dragCancelled )
	{
		pDragComponent = pComponent;

		if ( pDragComponent )
		{
			//initialize the drag object
			int sizeX = pComponent->getComponentWidth();
			int sizeY = pComponent->getComponentHeight();
			
			const char* pFile = pComponent->getIconFileName();

			FullPathFileName path;
			path.init( artPath, pFile, "tga" );

			dragIcon.setTexture( path );
			dragIcon.setComponent(*pComponent);
			dragIcon.resize( sizeX * ml::kCellW, sizeY * LogisticsComponent::YICON_FACTOR);
			dragIcon.setUVs( 0.f, 0.f, sizeX * 48.f, sizeY * 32.f );
			dragIcon.setColor( 0xffffffff );

			{
				int cw = std::clamp(sizeX, 1, 2);
				int ch = std::clamp(sizeY, 1, 5);
				selRect = &selRects[cw-1][ch-1];   // clamp: selRects is [2][5]
			}

			if ( pComponent->getType() == COMPONENT_FORM_JUMPJET )
			{
				selRect = &selJumpJetRect;
			}

		}
	}
}

void MechLabScreen::endDrag( )
{
	if ( pDragComponent && locationViewActive() )
	{
		endDragLocation();
		return;
	}

	float mouseX = userInput->getMouseX();
	float mouseY = userInput->getMouseY();
	if ( pDragComponent && rects[13].pointInside( mouseX, mouseY ) )
	{
		long x, y;

		// use selRect, it already has proper coords
		getMouseDiagramCoords( selRect->left(), selRect->top(), x, y );
		
		if ( mc2::components::finishGridDrop(x, y, bDragLeft, selI, selJ,
			[this](long& i, long& j) {
				return addComponent(pDragComponent, i, j);
			},
			[this](long& i, long& j) {
				return putBack(pDragComponent, i, j);
			}) )
		{
			componentListBox.SelectItem( -1 );
			selI = x;
			selJ = y;
			pSelectedComponent = pDragComponent;
		}

		updateDiagram();
 	
	}
	else
	{
		if (mc2::components::restoreGridDrag(bDragLeft, false,
			componentListBox.pointInside(mouseX, mouseY), false))
		{
			putBack(pDragComponent, selI, selJ);
			pSelectedComponent = pDragComponent;
		}
		if ( -1 == componentListBox.GetSelectedItem() )
		{
			if ( -1 == selI )
				selectFirstLBComponent();
		}
	}

	pDragComponent = nullptr;
	bDragLeft = 0;

	
}

// The dedicated Classic slot of the n-th installed electronics part (sensor, ECM, probe): a row above the weapon grid, inside the diagram's input rect.
// Electronics are stored off-grid as (-3, -3-id) (logisticsvariant.cpp), so this is the only place they have a screen position.
static void electronicsSlot( int n, long& x, long& y )
{
	x = ml::electronicsSlotX( n );
	y = ml::kElectronicsSlotY;
}

void MechLabScreen::getMouseDiagramCoords( long& x, long& y )
{

	long mouseX = userInput->getMouseX();
	long mouseY = userInput->getMouseY();

	getMouseDiagramCoords( mouseX, mouseY, x, y);

}

void MechLabScreen::getMouseDiagramCoords( long screenX, long screenY, long& x, long& y )
{
	x = -1; 
	y = -1;
	
	// get position under cursor
	int width = pVariant->getComponentAreaWidth();
	int height = pVariant->getComponentAreaHeight();
	
	long minX = rects[7 + 6 - std::clamp<int>(width, 1, 6)].left();
	long maxY = rects[7].bottom();
	long minY = maxY - height * LogisticsComponent::YICON_FACTOR;
	long maxX = minX + width * ml::kCellW;

	long mouseX = screenX;
	long mouseY = screenY;

	// over an installed sensor / ECM / probe in its dedicated slot: address it by its off-grid key so it can be picked up or inspected
	{
		long ids[128], xs[128], ys[128];
		long count = 128;
		pVariant->getComponentsWithLocation( count, ids, xs, ys );
		int shown = 0;
		for ( int i = 0; i < count; i++ )
		{
			LogisticsComponent* pc = LogisticsData::instance->getComponent( ids[i] ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
			if ( !pc || !pc->isElectronics() )
				continue;
			long slotX, slotY;
			electronicsSlot( shown++, slotX, slotY );
			if ( mouseX >= slotX && mouseX < slotX + pc->getComponentWidth() * static_cast<long>( ml::kCellW )
				&& mouseY >= slotY && mouseY < slotY + pc->getComponentHeight() * LogisticsComponent::YICON_FACTOR )
			{
				x = -3;
				y = -3 - pc->getID();
				return;
			}
		}
	}

	// are we in the right area?
	if ( mouseX >= rects[6].left() 
				&& mouseX <= rects[6].right()
				&& mouseY >= rects[6].top() 
				&& mouseY <= rects[6].bottom() 
				&& pVariant->getChassis()->jumpJetsAllowed() )
	{
		x = -2;
		y = -2;
	}
	else
//		if ( mouseX >= minX && mouseX <= maxX
//		&& mouseY >= minY && mouseY <= maxY )
	{
		// specificly, which square are we in
		x = (mouseX - minX)/ml::kCellW;
		y = (mouseY - minY)/LogisticsComponent::YICON_FACTOR;
	}
	
}

void MechLabScreen::diagramToScreen( long i, long j, long& x, long& y  )
{
	if ( i == -2 && j == -2 )
	{
		x = rects[6].left();
		y = rects[6].top();
		return;
	}

	if ( !pVariant )
	{
		x = 0;
		y = 0;
		return;
	}

	int height = pVariant->getComponentAreaHeight();
	int width = pVariant->getComponentAreaWidth();
	
	long minX = rects[7 + 6 - std::clamp<int>(width, 1, 6)].left();
	long maxY = rects[7].bottom();
	long minY = maxY - height * LogisticsComponent::YICON_FACTOR;

	x = minX + i * ml::kCellW;
	y = minY + j * LogisticsComponent::YICON_FACTOR;


}


void MechLabScreen::updateDiagram()
{
	if ( !pVariant || status != RUNNING )
		return;

	int width = pVariant->getComponentAreaWidth();
	long minX = rects[7 + 6 - std::clamp<int>(width, 1, 6)].left();
	long maxY = rects[7].bottom();

	long minY = maxY - pVariant->getComponentAreaHeight() * LogisticsComponent::YICON_FACTOR;

	long IDArray[128];
	long xLocs[128];
	long yLocs[128];
	componentCount = 128;


	pVariant->getComponentsWithLocation(  componentCount, IDArray, xLocs, yLocs );
	int electronicsShown = 0;
	for ( int i = 0; i < componentCount; i++ )
	{
		LogisticsComponent* pComponent = LogisticsData::instance->getComponent( IDArray[i] ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);

		long xLoc = minX + xLocs[i] * ml::kCellW;
		long yLoc = minY + yLocs[i] * LogisticsComponent::YICON_FACTOR;

		if ( pComponent->getType() == COMPONENT_FORM_JUMPJET )
		{
			xLoc =	rects[6].left();
			yLoc = rects[6].top();

		}
		else if ( pComponent->isElectronics() )
		{
			// Sensors, ECM and probes are stored off-grid ((-3, -3-id), logisticsvariant.cpp) and have a dedicated slot in the
			// row above the weapon grid. The grid maths above would put them off screen.
			electronicsSlot( electronicsShown++, xLoc, yLoc );
		}

		int sizeX = pComponent->getComponentWidth();
		int sizeY = pComponent->getComponentHeight();
	

		const char* pFile = pComponent->getIconFileName();

		FullPathFileName path;
		path.init( artPath, pFile, "tga" );

		componentIcons[i].setTexture( path );
		componentIcons[i].setComponent(*pComponent);
		componentIcons[i].resize( sizeX * ml::kCellW, sizeY * LogisticsComponent::YICON_FACTOR );
		componentIcons[i].setUVs( 0.f, 0.f, sizeX * 48.f, sizeY * 32.f );
		componentIcons[i].moveTo( xLoc, yLoc );
		componentIcons[i].setColor( 0xffffffff );
	}

	// update heat
	updateHeatMeter();
	updateArmorMeter();

	// update cost
	float newCost = pVariant->getCost();

	// figure out change
	float costChange = newCost - originalCost;

	if ( costChange != oldCBillsAmount )
	{
		previousAmount = oldCBillsAmount - costChange;
		curCount = .00001f;
		oldCBillsAmount = costChange;
		if ( previousAmount < 0 )
			soundSystem->playDigitalSample( WINDOW_OPEN );
		else
			soundSystem->playDigitalSample( WINDOW_CLOSE );
	}




}

int MechLabScreen::selectFirstDiagramComponent()
{
	if ( !pVariant )
		return -1;
	int count = 0;
	bool bFound = 0;
	componentListBox.SelectItem( -1 );
	for ( int j = 0; j < pVariant->getComponentAreaHeight(); j++ )
	{
		for ( int i = 0; i < pVariant->getComponentAreaWidth(); i++ )
		{
			LogisticsComponent* pComp = pVariant->getCompAtLocation(i, j, selI, selJ ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
			if ( pComp )
			{
				count++;
				bFound = true;
				pSelectedComponent = pComp;

				break;
			}
		}
		if ( bFound )
			break;
	}

	if ( !bFound )
	{
		selI = -1;
		selJ = -1;
		return -1;
	}

	return count;
}
int MechLabScreen::selectFirstLBComponent()
{
	selI = selJ = -1;
	pSelectedComponent = nullptr;
	int index =  componentListBox.selectFirstAvailableComponent();
	return index;
}
void MechLabScreen::removeComponent( long i, long j )
{

	long tmpX, tmpY;
	LogisticsComponent* pComp = pVariant->getCompAtLocation(i, j, tmpX, tmpY ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
	if ( fixedPart( pComp ) )
		return;
	if ( pComp )
	{
		if ( !pComp->isAvailable() && !LogisticsData::instance->rules().weaponSupply )
		{
			// In a drag a dialog would take the button-up, and the release would put the part back.
			if ( pDragComponent )
				showDropRefusal( "You cannot buy this part again yet." );
			else
			{
				LogisticsOneButtonDialog::instance()->setText(IDS_MC_UNAVAILABLE_TECH, IDS_DIALOG_OK, IDS_DIALOG_OK);
				LogisticsOneButtonDialog::instance()->begin();
				bErrorDlg = true;
			}
		}
	}
	long tmpHeat = pVariant->getHeat();
	long tmpArmor = pVariant->getArmor();
	const auto removed = pVariant->removeComponent( i, j );
	MC2_LOG(Ui, Info, "mechlab: part removed id={} name={} ok={}", pComp ? pComp->getID() : -1, pComp ? pComp->getName() : "none", removed.has_value());

	if ( tmpHeat != pVariant->getHeat() )
	{
		oldHeat = tmpHeat;
		heatTime = .0001f;
	}
	else if ( tmpArmor != pVariant->getArmor() )
	{
		oldArmor = tmpArmor;
		armorTime = .0001f;
	}
	updateDiagram();
			
}
// The working copy goes back to a snapshot. Money (cost of changes), parts, weight and heat are all computed from the
// working copy, so they go back with it: nothing is bought or sold before ACCEPT.
void MechLabScreen::restoreVariant( const LogisticsVariant& to )
{
	const long heatBefore = pVariant->getHeat();
	const long armorBefore = pVariant->getArmor();
	const std::string name = pVariant->getName();
	*pVariant = to;
	pVariant->setName( name );
	pSelectedComponent = nullptr;
	pInspectedComponent = nullptr;
	selI = selJ = -1;
	if ( heatBefore != pVariant->getHeat() ) { oldHeat = heatBefore; heatTime = .0001f; flashHeatRange = false; }
	if ( armorBefore != pVariant->getArmor() ) { oldArmor = armorBefore; armorTime = .0001f; }
	updateDiagram();
	if ( -1 == selectFirstDiagramComponent() )
		selectFirstLBComponent();
}

void MechLabScreen::undoEdit()
{
	if ( !pVariant || pDragComponent )
		return;
	const auto previous = undoHistory.undo();
	if ( !previous )
	{
		showDropRefusal( "Nothing to undo." );
		soundSystem->playDigitalSample( LOG_WRONGBUTTON );
		return;
	}
	// the layout first: restoreVariant redraws the diagram for the layout that is active
	if ( previous->locations != mc2::options::current().mechLabLocations )
		setLayoutPreference( previous->locations );
	restoreVariant( previous->variant );
	if ( !mc2::str::iequals( varName, previous->varName ) )
	{	// the dropdown, the name and the reference readout go back with the parts
		varName = previous->varName;
		variantList.EditBox().setEntry( varName );
		for ( long row = 0; row < variantList.ListBox().GetItemCount(); ++row )
		{
			const auto* item = dynamic_cast<aTextListItem*>( variantList.ListBox().GetItem( row ) );
			if ( item && mc2::str::iequals( item->getText(), varName ) )
			{
				variantList.SelectItem( row );
				// SelectItem leaves a pending pick that aComboBox::update() sends as aMSG_SELCHANGED: swapVariant would
				// then put the catalog variant over the restored parts. Only the shown row moves.
				variantList.ListBox().SelectItem( -1 );
				break;
			}
		}
		LogisticsVariant* named = LogisticsData::instance->getVariant( varName.c_str() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
		if ( named ) setCanonReadoutFor( named->getName() ); else canonReadout.clear();
	}
	MC2_LOG(Ui, Info, "mechlab: undo, {} steps left", undoHistory.depth());
	soundSystem->playDigitalSample( LOG_SELECT );
}

// The stock fit of the 'Mech: the catalog variant the list shows, else the first catalog variant of the chassis.
LogisticsVariant* MechLabScreen::stockVariant()
{
	if ( !pVariant )
		return nullptr;
	LogisticsVariant* named = LogisticsData::instance->getVariant( varName.c_str() ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
	if ( named && named->isDesignerMech() && named->getChassis() == pVariant->getChassis() )
		return named;
	int count = 0;
	LogisticsData::instance->getChassisVariants( pVariant->getChassis(), nullptr, count );
	std::vector<LogisticsVariant*> all( static_cast<std::size_t>( count ) + 1, nullptr );
	count = static_cast<int>( all.size() );
	LogisticsData::instance->getChassisVariants( pVariant->getChassis(), all.data(), count );
	LogisticsVariant* first = nullptr;
	for ( int i = 0; i < count; ++i )
		if ( all[i] && all[i]->isDesignerMech() && ( !first || all[i]->getFileID() < first->getFileID() ) )
			first = all[i];
	return first;
}

void MechLabScreen::resetToStock()
{
	if ( !pVariant || pDragComponent )
		return;
	auto refuse = [](std::string_view why) {
		showDropRefusal( why );
		soundSystem->playDigitalSample( LOG_WRONGBUTTON );
	};
	LogisticsVariant* stock = stockVariant();
	if ( !stock )
		return refuse( "This 'Mech has no stock fit to go back to." );
	if ( *stock == *pVariant )
		return refuse( "Already the stock fit." );

	auto partsOf = []( LogisticsVariant& v ) {
		long count = v.getComponentCount();
		std::vector<LogisticsComponent*> parts( static_cast<std::size_t>( count ), nullptr );
		v.getComponents( count, parts.data() );
		return parts;
	};
	// A part is owned when the 'Mech had it on entry; otherwise it must be for sale.
	std::map<int, int> owned;
	if ( const LabSnapshot* entry = undoHistory.entry() )
	{
		LogisticsVariant entryCopy( entry->variant );
		for ( LogisticsComponent* part : partsOf( entryCopy ) )
			if ( part ) ++owned[part->getID()];
	}
	std::string missing;
	std::vector<int> named;
	for ( LogisticsComponent* part : partsOf( *stock ) )
	{
		if ( !part || part->isAvailable() )
			continue;
		if ( LogisticsData::instance->rules().weaponSupply && part->isWeapon() )
			continue;	// the weapon supply check below decides
		if ( owned[part->getID()] > 0 ) { --owned[part->getID()]; continue; }
		if ( std::find( named.begin(), named.end(), part->getID() ) != named.end() )
			continue;
		named.push_back( part->getID() );
		missing += ( missing.empty() ? "" : ", " );
		missing += part->getName();
	}
	if ( !missing.empty() )
		return refuse( "Cannot go back to stock: not for sale: " + missing + "." );
	if ( !LogisticsData::instance->settleWeaponSupply( stock, false ) )
		return refuse( "Cannot go back to stock: the weapon supply is short." );
	const float costChange = stock->getCost() - originalCost;
	if ( !cheatInfiniteMoney() && costChange > LogisticsData::instance->getCBills() )
		return refuse( std::format( "Cannot go back to stock: {} more C-bills needed.", static_cast<long>( costChange - LogisticsData::instance->getCBills() ) ) );

	restoreVariant( *stock );
	pVariant->materializeElectronics();
	updateDiagram();
	MC2_LOG(Ui, Info, "mechlab: reset to stock {}", stock->getName());
	soundSystem->playDigitalSample( LOG_SELECT );
}

// The values after adding the part the pointer is on in the list: the same addComponent the ADD button uses, on a scratch copy.
void MechLabScreen::updateAddPreview()
{
	addPreview.on = false;
	const long mx = userInput->getMouseX();
	const long my = userInput->getMouseY();
	if ( !pVariant || pDragComponent || !componentListBox.pointInside( mx, my ) )
		return;
	LogisticsComponent* part = nullptr;
	for ( long i = 0; i < componentListBox.GetItemCount() && !part; ++i )
	{
		aListItem* item = componentListBox.GetItem( i );
		if ( item && item->pointInside( mx, my ) )
			part = static_cast<ComponentListItem*>( item )->getComponent();
	}
	if ( !part || fixedPart( part ) || canAddComponent( part ) != 0 )
		return;
	LogisticsVariant scratch( *pVariant );
	long x = -1, y = -1;
	if ( scratch.addComponent( part, x, y ) == NO_ERR )
		addPreview = { true, scratch.getHeat(), scratch.getMaxHeat(), static_cast<int>( scratch.getArmor() ), static_cast<float>( scratch.getWeight() ) };
	else	// a layout the scratch copy cannot place into: the part's own numbers
		addPreview = { true, pVariant->getHeat() + static_cast<int>( part->getHeat() ), pVariant->getMaxHeat(), static_cast<int>( pVariant->getArmor() ), static_cast<float>( pVariant->getWeight() ) + part->getWeight() };
	if ( addPreview.heat == pVariant->getHeat() && addPreview.maxHeat == pVariant->getMaxHeat()
		&& addPreview.armor == pVariant->getArmor() && addPreview.weight == static_cast<float>( pVariant->getWeight() ) )
		addPreview.on = false;
}

bool MechLabScreen::canRemoveComponent( LogisticsComponent* pComp )
{
	if ( fixedPart( pComp ) )
		return 0;
	if ( pComp && pComp->getType() == COMPONENT_FORM_HEATSINK )
	{
		if ( !mc2::components::coolingAllowsRemoval(pVariant->getMaxHeat(),
			pComp->getDamage(), pVariant->getHeat()) )
			return 0;
	}

	return 1;
}
bool MechLabScreen::fixedPart( const LogisticsComponent* pComp ) const
{
	return pComp && mc2::components::fixedElectronics( fixedElectronics_, pComp->isElectronics() );
}


//*************************************************************************************************
// end of file ( MechLabScreen.cpp )

//*************************************************************************************************
// MECHLAB-LOC-1: location view (package / BT2018 chassis). Layout, hit rects and refusal reasons
// are the pure code/mechlab_loc_layout.h; every rect below is drawn AND hit-tested from it.
//*************************************************************************************************
namespace {
struct LocItem { LogisticsComponent* comp; long x, y; const char* label = nullptr; };
int armorHeld = -1;
float armorRepeatTime = 0.f;
int s_locHover = -1;
bool s_locLegal[ml::kPanelCount] = {};
std::string s_locReason[ml::kPanelCount];
ml::LocViewState s_locView;   // per-panel scroll offsets (first visible item) + the doll icon key

void locResetViewState()   // lab entry/exit and variant swap: no stale scroll, hover, refusal text or icon key
{
	s_locView.reset();
	armorHeld = -1;
	s_locHover = -1;
	for ( bool& b : s_locLegal ) b = false;
	for ( std::string& r : s_locReason ) r.clear();
}

const mc2pkg::PackageChassis* locPackage(const LogisticsVariant* v)
{
	return (v && v->getChassis()) ? v->getChassis()->getPackage() : nullptr;
}
std::optional<int> regionOfPanel(const mc2pkg::PackageChassis* pc, int panel)
{
	for (size_t k = 0; pc && k < pc->regions.size(); ++k)
		if (pc->regions[k].location == ml::panelName(panel)) return static_cast<int>(k);
	return std::nullopt;
}
void gatherPlaced(LogisticsVariant* v, std::vector<mc2pkg::Placed>& placed, std::vector<LogisticsComponent*>& comps)
{
	placed.clear();
	comps.clear();
	long ids[128], xs[128], ys[128];
	LogisticsComponent* arr[128];
	long n = 128, n2 = 128;
	if (v->getComponentsWithLocation(n, ids, xs, ys) != 0 || v->getComponents(n2, arr) != 0) return;
	for (long i = 0; i < n && i < n2; ++i)
	{
		mc2pkg::Placed p;
		p.x = static_cast<int>(xs[i]); p.y = static_cast<int>(ys[i]);
		p.w = arr[i]->getComponentWidth(); p.h = arr[i]->getComponentHeight();
		switch (arr[i]->getType())
		{
			case COMPONENT_FORM_WEAPON_ENERGY: case COMPONENT_FORM_WEAPON: p.category = mc2pkg::Mount::Energy; break;
			case COMPONENT_FORM_WEAPON_BALLISTIC: p.category = mc2pkg::Mount::Ballistic; break;
			case COMPONENT_FORM_WEAPON_MISSILE: p.category = mc2pkg::Mount::Missile; break;
			default: break;
		}
		p.ordinal = arr[i]->getID();
		p.weight = arr[i]->getWeight();
		placed.push_back(p);
		comps.push_back(arr[i]);
	}
}
void gatherPanelItems(LogisticsVariant* v, int panel, std::vector<LocItem>& out)
{
	out.clear();
	const auto* pc = locPackage(v);
	const int ri = regionOfPanel(pc,panel).value_or(-1);
	std::vector<mc2pkg::Placed> placed;
	std::vector<LogisticsComponent*> comps;
	gatherPlaced(v,placed,comps);
	const auto record = v->locationRecord();
	const auto& layout = v->getChassis()->getLocationLayout();
	const bool authored = pc && layout.has_value();
	int used = 0;
	for (size_t i=0; i<placed.size(); ++i) {
		const bool here = comps[i]->isElectronics() ? panel == 0 : pc && !authored ? ri >= 0 && placed[i].x >= 0 && pc->regions[ri].contains(placed[i].x,placed[i].y)
			: i < record.items.size() && record.items[i].location == panel;
		if (!here) continue;
		used += placed[i].w * placed[i].h;
		// Armor plating (BULK) occupies cells and is listed like any item so it can be selected, dragged and removed.
		out.push_back({comps[i],comps[i]->isElectronics() ? -3 : placed[i].x,
			comps[i]->isElectronics() ? -3 - comps[i]->getID() : placed[i].y});
	}
	static constexpr const char* fixed[8][2] = {{"Cockpit","Life support"},{"Engine","Gyro"},{nullptr,nullptr},{nullptr,nullptr},
		{"Shoulder","Arm actuator"},{"Shoulder","Arm actuator"},{"Hip","Leg actuator"},{"Hip","Leg actuator"}};
	for (const char* name : fixed[panel]) if (name) out.push_back({nullptr,-1,-1,name});
	const int capacity = authored ? std::min(12, layout->locations[panel].slots) : ri >= 0 ? pc->regions[ri].w*pc->regions[ri].h : 0;
	if (authored) used = static_cast<int>(out.size());
	for (int empty=used; empty<capacity; ++empty)
		out.push_back({nullptr,-1,-1,"- empty -"});
}void refreshLocationVerdicts(LogisticsVariant* v, LogisticsComponent* cand)
{
	const mc2pkg::PackageChassis* pc = locPackage(v);
	for (int p = 0; p < ml::kPanelCount; ++p) {
		s_locLegal[p] = false;
		s_locReason[p].clear();
		if (!cand || p >= ml::kLocationCount) continue;
		if (cand->isElectronics() && p != 0) { s_locReason[p] = "Head electronics only"; continue; }
		const int ri = regionOfPanel(pc, p).value_or(-1);
		if (!pc) {
			long x = -1, y = -1;
			const int refusal = v->canAddComponent(cand, x, y);
			const int type = cand->getType();
			const bool weapon = type == COMPONENT_FORM_WEAPON || type == COMPONENT_FORM_WEAPON_ENERGY || type == COMPONENT_FORM_WEAPON_BALLISTIC || type == COMPONENT_FORM_WEAPON_MISSILE;
			s_locLegal[p] = !refusal && (!weapon || v->stockWeaponLocation(cand,p).has_value());
			if (refusal) s_locReason[p] = mc2::components::placementRefusal(refusal);
			if (weapon && !v->stockWeaponLocation(cand,p))
				s_locReason[p] = std::string("no ") + (type == COMPONENT_FORM_WEAPON_BALLISTIC ? "ballistic" : type == COMPONENT_FORM_WEAPON_MISSILE ? "missile" : "energy") + " hardpoint in " + ml::panelTitle(p);
		}
		else if (cand->getType() == COMPONENT_FORM_JUMPJET || cand->isElectronics()) {
			long x = -1, y = -1;
			const int refusal = v->canAddComponent(cand, x, y);
			s_locLegal[p] = !refusal;
			s_locReason[p] = refusal == JUMPJETS_NOT_ALLOWED ? "No jump jets" :
				refusal == ONLY_ONE_JUMPJET_ALLOWED ? "Jets installed" :
				refusal ? mc2::components::placementRefusal(refusal) : "ADD special slot";
		}
		else if (ri < 0) s_locReason[p] = "no slots here";
		else {
			auto place = v->packageLocationPlace(cand, ri);
			s_locLegal[p] = place.legal;
			s_locReason[p] = std::move(place.reason);
		}
	}
}
// A unit tracks 10 ammo kinds (MAX_AMMO_TYPES, mover.h; energy weapons share one); a design past that has weapons that cannot fire.
bool tooManyAmmoKinds(const std::vector<LogisticsComponent*>& comps)
{
	std::vector<long> kinds;
	for (LogisticsComponent* c : comps) {
		if (!c || c->getID() < 0 || c->getID() >= MasterComponent::numComponents) continue;
		MasterComponent& m = MasterComponent::masterList[c->getID()];
		const ComponentFormType form = m.getForm();
		if (form != COMPONENT_FORM_WEAPON && form != COMPONENT_FORM_WEAPON_ENERGY && form != COMPONENT_FORM_WEAPON_BALLISTIC && form != COMPONENT_FORM_WEAPON_MISSILE) continue;
		const long kind = m.getWeaponAmmoType() != WEAPON_AMMO_NONE ? static_cast<long>(m.getWeaponAmmoMasterId()) : -1;
		if (std::find(kinds.begin(),kinds.end(),kind) == kinds.end()) kinds.push_back(kind);
	}
	return kinds.size() > 10;
}
const char* mountLetter(mc2pkg::Mount m)
{
	switch (m) {
		case mc2pkg::Mount::Energy: return "E";
		case mc2pkg::Mount::Ballistic: return "B";
		case mc2pkg::Mount::Missile: return "M";
		case mc2pkg::Mount::AntiPersonnel: return "A";
		default: return "?";
	}
}
}

bool MechLabScreen::locationViewActive() const
{
	// A design that overflows the CLASSIC grid can only be shown by LOCATIONS: the view is forced on, never lossy.
	const bool on = pVariant && ( mc2::options::current().mechLabLocations || pVariant->hasOffGridComponents() );
	if ( pVariant )
		pVariant->setOffGridPlacement( on );   // LOCATIONS adds are never limited by the CLASSIC grid
	return on;
}

void MechLabScreen::setLocationView( bool on )
{
	if ( mc2::options::current().mechLabLocations == on || pDragComponent )
		return;
	// CLASSIC is a backpack grid with no hardpoints, EXPERIMENTAL places by location and hardpoint: a design never carries
	// across, so switching unequips every weapon and item (armor stays; CANCEL still restores the saved design) (owner 12-03).
	bool hasMounted = false;
	if ( pVariant && pVariant->getComponentCount() > 0 )
	{
		std::vector<LogisticsComponent*> parts( static_cast<std::size_t>( pVariant->getComponentCount() ) );
		long count = pVariant->getComponentCount();
		if ( pVariant->getComponents( count, parts.data() ) == 0 )
			for ( long i = 0; i < count; ++i )
				if ( parts[i] && parts[i]->getType() != COMPONENT_FORM_BULK ) { hasMounted = true; break; }
	}
	if ( hasMounted )
	{
		pendingLocationView = on;
		bLayoutConfirm = true;
		LogisticsOKDialog::instance()->setText( IDS_DIALOG_OK, IDS_DIALOG_NO, IDS_DIALOG_YES );
		LogisticsOKDialog::instance()->setText( "The other layout starts with an empty 'Mech. Remove all weapons and switch?" );
		LogisticsOKDialog::instance()->begin();
		return;
	}
	applyLocationView( on );
}

void MechLabScreen::applyLocationView( bool on )
{
	const int stripped = pVariant ? ( fixedElectronics_ ? stripWeaponsKeepingElectronics( pVariant ) : pVariant->stripWeapons() ) : 0;
	if ( stripped > 0 )
		showDropRefusal( "All weapons removed. CANCEL brings them back." );
	setLayoutPreference( on );
	updateDiagram();
}

void MechLabScreen::setLayoutPreference( bool on )
{
	const auto previous = prefs.render;
	prefs.render.mechLabLocations = on;
	if ( !prefs.save() )
		prefs.render = previous;
	auto options = mc2::options::current();
	options.mechLabLocations = on;
	mc2::options::publish( options );
	MC2_LOG(Ui, Info, "mechlab: layout={}", on ? "EXPERIMENTAL" : "CLASSIC");
}

MechLabScreen::LabSnapshot MechLabScreen::snapshot() const
{
	return LabSnapshot{ *pVariant, varName, mc2::options::current().mechLabLocations };
}

std::optional<MechLabScreen::PlacedAt> MechLabScreen::placeInPanel( LogisticsComponent* pComponent, int panel )
{
	if ( fixedPart( pComponent ) ) return std::nullopt;
	if (pComponent->isElectronics() && panel != 0) return std::nullopt;
	const mc2pkg::PackageChassis* pc = locPackage( pVariant );
	const int ri = regionOfPanel( pc, panel ).value_or( -1 );
	std::string reason;
	LogisticsVariant::LocationPlace place;
	if ( ri >= 0 )
	{
		place = pVariant->packageLocationPlace( pComponent, ri );
		reason = place.reason;
	}
	long x = place.x, y = place.y;
	if ( !pc || pComponent->isElectronics() )
	{	// stock chassis have no slot table: any panel drop uses the legacy grid auto-placement and the item shows where the layout record puts it
		if ( !pc )
		{
			refreshLocationVerdicts(pVariant,pComponent);
			if (!s_locLegal[panel]) { showDropRefusal(s_locReason[panel]); return std::nullopt; }
		}
		x = y = -1;
		const int refusal = pVariant->canAddComponent( pComponent, x, y );
		if ( refusal )
		{
			showDropRefusal( mc2::components::placementRefusal( refusal ) );
			soundSystem->playDigitalSample( LOG_WRONGBUTTON );
			return std::nullopt;
		}
	}
	else if ( ri < 0 || !place.legal )
	{
		showDropRefusal( std::string( ml::panelTitle( panel ) ) + ": " + ( ri < 0 ? "no equipment slots here." : reason ) );
		soundSystem->playDigitalSample( LOG_WRONGBUTTON );
		return std::nullopt;
	}
	if (0 != addComponent(pComponent,x,y,panel))
		return std::nullopt;
	// the placed INSTANCE: its cell is what Remove, selection and the highlight use (several copies share one component)
	std::vector<LocItem> items;
	gatherPanelItems( pVariant, panel, items );
	for ( size_t k = 0; k < items.size(); ++k )
		if ( ml::isSelectedInstance( items[k].x, items[k].y, x, y ) )
			s_locView.scroll[panel] = ml::scrollToReveal( static_cast<int>( items.size() ), s_locView.scroll[panel], static_cast<int>( k ), panel );
	return PlacedAt{ x, y };
}

void MechLabScreen::endDragLocation()
{
	const int panel = ml::panelAt( static_cast<float>( userInput->getMouseX() ), static_cast<float>( userInput->getMouseY() ) ).value_or( -1 );
	std::optional<PlacedAt> placed;
	if ( panel >= 0 && panel < ml::kLocationCount )
		placed = placeInPanel( pDragComponent, panel );
	if ( placed )
	{
		componentListBox.SelectItem( -1 );
		selI = placed->x;
		selJ = placed->y;
		pSelectedComponent = pDragComponent;
	}
	else if ( mc2::components::restoreGridDrag( bDragLeft, false,
		panel < 0 && componentListBox.pointInside( static_cast<float>( userInput->getMouseX() ), static_cast<float>( userInput->getMouseY() ) ), false ) )
	{	// a drop on empty space or a refused drop returns to its slot; a row dropped on the inventory list stays removed (legacy grid endDrag)
		putBack( pDragComponent, selI, selJ, dragBodyLocation );
		pSelectedComponent = pDragComponent;
	}
	else if ( -1 == componentListBox.GetSelectedItem() && -1 == selI )
		selectFirstLBComponent();
	updateDiagram();
	pDragComponent = nullptr;
	bDragLeft = 0;
	dragBodyLocation = -1;
}

void MechLabScreen::updateLocationInput()
{
	auto refuseRemoval = [this]() {
		showDropRefusal("Not enough cooling: remove weapons first.");
		soundSystem->playDigitalSample( LOG_WRONGBUTTON );
	};
	if ( pDragComponent && ( gos_GetKeyStatus( KEY_LMOUSE ) == KEY_FREE ||
		userInput->isRightClick() || userInput->getKeyDown( KEY_ESCAPE ) ) )
	{
		if ( mc2::components::restoreGridDrag( bDragLeft, false, false, true ) )
		{
			putBack( pDragComponent, selI, selJ, dragBodyLocation );
			pSelectedComponent = pDragComponent;
		}
		pDragComponent = nullptr;
		bDragLeft = false;
		dragBodyLocation = -1;
		dragCancelled = true;
		updateDiagram();
		return;
	}
	if ( dragCancelled )
		return;
	const float mx = static_cast<float>( userInput->getMouseX() );
	const float my = static_cast<float>( userInput->getMouseY() );
	int hitArmor = -1;
	for (int p=0; p<8; ++p) for (bool rear : {false,true}) {
		if (rear && !ml::torso(p)) continue;
		for (bool plus : {false,true}) if (ml::stepperRect(p,rear,plus).contains(mx,my))
			hitArmor = ((rear ? p+7 : p)*2) + (plus ? 1 : 0);
	}
	const bool down = gos_GetKeyStatus(KEY_LMOUSE) != KEY_FREE;
	if (!down || pDragComponent) armorHeld = -1;
	if (!pDragComponent && hitArmor >= 0) {
		const bool enabled = !MPlayer && pVariant->getChassis()->armorEditable && !pVariant->omniRulesApply();
		if (!enabled) showDropRefusal(MPlayer ? "Armor editing disabled in multiplayer" : pVariant->omniRulesApply() ? mc2::components::placementRefusal(OMNI_ARMOR_FIXED) : "Armor display-only: invalid chassis data");
		if (enabled && (userInput->isLeftClick() || userInput->isLeftDoubleClick())) {
			armorHeld = hitArmor; armorRepeatTime = .3f;	// first repeat after the .3 s delay
			pVariant->stepArmor(hitArmor/2,hitArmor%2 ? 1 : -1);
		}
		if (enabled && down && armorHeld == hitArmor) {
			const float dt = std::clamp(frameLength,0.f,0.1f);
			armorRepeatTime -= dt;
			while (armorRepeatTime <= 0.f) {
				pVariant->stepArmor(hitArmor/2,hitArmor%2 ? 1 : -1); armorRepeatTime += .06f;
			}
		}
		return;
	}
	LogisticsComponent* cand = pDragComponent ? pDragComponent
		: ( pInspectedComponent ? pInspectedComponent : ( -1 != componentListBox.GetSelectedItem() ? componentListBox.getComponent() : nullptr ) );
	refreshLocationVerdicts( pVariant, cand );
	s_locHover = ml::panelAt( mx, my ).value_or( -1 );
	if (cand && s_locHover >= 0 && s_locHover < ml::kLocationCount && !s_locLegal[s_locHover])
		showDropRefusal(s_locReason[s_locHover]);

	std::vector<LocItem> items;
	const int dragPanel = ml::panelAt( static_cast<float>( userInput->getMouseDragX() ), static_cast<float>( userInput->getMouseDragY() ) ).value_or( -1 );
	// the press origin (not the current hover) picks the drag source: a fast move that leaves the panel before the threshold still drags
	bool dragStarted = false;
	if ( !pDragComponent && dragPanel >= 0 && dragPanel < ml::kLocationCount &&
		input::capture::startsWidgetDrag( userInput->isLeftDrag(), true ) )
	{
		std::vector<LocItem> origin;
		gatherPanelItems( pVariant, dragPanel, origin );
		const int orow = ml::itemIndexAt( dragPanel, static_cast<int>( origin.size() ), s_locView.scroll[dragPanel],
			static_cast<float>( userInput->getMouseDragX() ), static_cast<float>( userInput->getMouseDragY() ) ).value_or( -1 );
		if ( orow >= 0 && orow < static_cast<int>( origin.size() ) )
		{
			const LocItem it = origin[orow];
			if ( it.comp && !fixedPart( it.comp ) )
			{
				if ( canRemoveComponent( it.comp ) )
				{
					selI = it.x;
					selJ = it.y;
					componentListBox.SelectItem( -1 );
					beginDrag( it.comp );
					dragStarted = true;
					pSelectedComponent = it.comp;
					bDragLeft = true;
					dragBodyLocation = dragPanel;
					removeComponent( it.x, it.y );
					setComponent( it.comp );
					updateDiagram();
				}
				else
					refuseRemoval();
			}
		}
	}
	if ( !dragStarted && s_locHover >= 0 && s_locHover < ml::kLocationCount )
	{
		gatherPanelItems( pVariant, s_locHover, items );
		const int count = static_cast<int>( items.size() );
		s_locView.scroll[s_locHover] = ml::clampScroll( count, s_locView.scroll[s_locHover], s_locHover );
		bool arrowClicked = false;
		if ( count > ml::visibleRows(s_locHover) )
		{
			if ( const long wheel = userInput->getMouseWheelDelta() )
			{
				s_locView.scroll[s_locHover] = ml::scrollByWheel( count, s_locView.scroll[s_locHover], wheel, s_locHover );
				userInput->clearMouseWheelDelta();
			}
			if ( userInput->isLeftClick() )
				for ( const bool down : { false, true } )
					if ( ml::scrollArrowRect( s_locHover, down ).contains( mx, my ) )
					{
						s_locView.scroll[s_locHover] = ml::clampScroll( count, s_locView.scroll[s_locHover] + ( down ? 1 : -1 ), s_locHover );
						arrowClicked = true;
					}
		}
		const int row = arrowClicked ? -1 : ml::itemIndexAt( s_locHover, count, s_locView.scroll[s_locHover], mx, my ).value_or( -1 );
		const LocItem* item = ( row >= 0 && row < static_cast<int>( items.size() ) && items[row].comp ) ? &items[row] : nullptr;
		if ( item && item->comp )
			::helpTextID = IDS_HELP_COMP0 + item->comp->getID();
		if ( userInput->isLeftDoubleClick() )
		{
			if ( item && item->comp && !fixedPart( item->comp ) )
			{
				if ( canRemoveComponent( item->comp ) )
				{
					removeComponent( item->x, item->y );
					componentListBox.SelectItem( -1 );
					pSelectedComponent = nullptr;
					selI = selJ = -1;
					if ( -1 == selectFirstDiagramComponent() )
						selectFirstLBComponent();
				}
				else
					refuseRemoval();
			}
		}
		else if ( userInput->isLeftClick() )
		{
			if ( item && item->comp && !fixedPart( item->comp ) )
			{
				selI = item->x;
				selJ = item->y;
				pInspectedComponent = nullptr;
				pSelectedComponent = item->comp;
				setComponent( item->comp );
				soundSystem->playDigitalSample( LOG_SELECT );
				componentListBox.SelectItem( -1 );
			}
			else if ( !arrowClicked && cand )
			{
				LogisticsComponent* component = cand;   // the part the header and the verdicts show
				if ( const auto placed = placeInPanel( component, s_locHover ) )
				{
					selI = placed->x; selJ = placed->y;
					pSelectedComponent = component;
					pInspectedComponent = nullptr;
					componentListBox.SelectItem( -1 );
				}
			}
		}
	}
	if ( userInput->leftMouseReleased() && pDragComponent )
		endDrag();
}

void MechLabScreen::drawLocationView(float tbSx, float tbSy, float tbOx, float tbOy, int xOffset, int yOffset)
{
	if (!pVariant) return;
	const ml::Canvas cv{tbSx,tbSy,tbOx,tbOy};
	const auto* pc = locPackage(pVariant);
	auto screen = [&](ml::Rect r) { r.x += xOffset; r.y += yOffset; return ml::toScreen(r,cv); };
	auto fill = [&](ml::Rect r, std::uint32_t color, bool filled = true) {
		r = screen(r); GuiRuntime::DrawUiRect(r.x,r.y,r.w,r.h,color,filled);
	};
	auto text = [&](ml::Rect r, std::string value, std::uint32_t color = 0xffa0b0c0, float size = 8.f, int align = 0) {
		if (locationViewActive() && color != 0xff808890) color = 0xffc66600;	// the toggle sits on blue: orange is unreadable there
		r = screen(r);
		const int pixels = static_cast<int>(size*tbSy);
		std::vector<std::string> lines;
		bool truncated = false;
		while (!value.empty() && GuiRuntime::CalcUiTextWrapLines((value+(truncated ? "..." : "")).c_str(),r.w,pixels,"",lines) && lines.size()>1) {
			size_t cut = value.size()-1;
			while (cut>0 && (static_cast<unsigned char>(value[cut])&0xc0)==0x80) --cut;
			value.resize(cut); truncated = true;
		}
		if (truncated) value += "...";
		GuiRuntime::DrawUiText(r.x,r.y,r.w,r.h,value.c_str(),color,pixels,align,"");
	};
	const bool on = locationViewActive();
	mc2::chrome::toggle(on, !bLayoutConfirm && !bSaveDlg && !bErrorDlg && !pDragComponent && previewHeld < 0, layoutFocus, tbSx, tbSy, tbOx + xOffset * tbSx, tbOy + yOffset * tbSy);
	if (!on) return;
	// Nine-slice the stock yellow/black button brackets, preserving their corners.
	auto frame = [&](ml::Rect r) {
		const float u[]{0,5,171,176}, v[]{80,85,117,122};
		const float x[]{r.x,r.x+2,r.x+r.w-2,r.x+r.w}, y[]{r.y,r.y+2,r.y+r.h-2,r.y+r.h};
		for (int row=0; row<3; ++row) for (int col=0; col<3; ++col) {
			if (row == 1 && col == 1) continue;
			locationFrame.setUVs(u[col],v[row],u[col+1],v[row+1]);
			locationFrame.moveTo(static_cast<long>(x[col])+xOffset,static_cast<long>(y[row])+yOffset);
			locationFrame.resize(static_cast<long>(x[col+1]-x[col]),static_cast<long>(y[row+1]-y[row]));
			locationFrame.render();
		}
	};
	static constexpr const char* labels[]{"ADD","REMOVE","STRIP ARMOR","MAX ARMOR","STRIP WEAPONS"};
	for (int i=0; i<5; ++i) {
		const auto r = ml::actionRect(i); fill(r,0xff000000); frame(r);
		aButton* pButton = getButton(ml::actionId(i));
		const bool enabled = i >= 2 || (pButton && pButton->isEnabled());
		text({r.x+3,r.y+2,r.w-6,r.h-4},labels[i],enabled ? 0xffc66600 : 0xff808890,11,2);
	}
	const auto allocation = pVariant->armorAllocation(MPlayer != nullptr);
	const auto cap = pVariant->armorCapacity();
	const int pool = pVariant->getArmor();
	const bool editable = !MPlayer && pVariant->getChassis()->armorEditable && !pVariant->omniRulesApply();
	std::vector<mc2pkg::Placed> placed;
	std::vector<LogisticsComponent*> comps;
	gatherPlaced(pVariant,placed,comps);
	const auto mountOf = pc ? mc2pkg::assignMounts(*pc,placed) : std::vector<int>{};
	// Layout-warning cause: the first item whose placement check fails, and why (also tinted and explained on hover below).
	const auto layoutRecord = pVariant->locationRecord();
	const auto& why = layoutRecord.grandfatherReason;
	const bool layoutWarn = layoutRecord.grandfathered && why.item >= 0 && why.item < static_cast<int>(comps.size());
	const std::string whyText = layoutWarn ? std::string(comps[why.item]->getName())+" - "+mc2pkg::verdictText(why.verdict)+" ("+mc2pkg::locationShortName(why.location)+")" : std::string();
	for (int p=0; p<8; ++p) {
		const auto r = ml::panelRect(p);
		fill(r,0xe8101820);
		const bool candidate = pDragComponent || pInspectedComponent || componentListBox.GetSelectedItem() != -1;
		if (candidate) fill(r,s_locLegal[p] ? 0xff40ff80 : 0xffff4040,false);
		frame(r);
		text({r.x+5,r.y+3,r.w-10,11},ml::panelTitle(p),0xffffffff,9);
		for (bool rear : {false,true}) {
			if (rear && !ml::torso(p)) continue;
			const int loc = rear ? p+7 : p;
			const auto row = ml::armorRowRect(p,rear);
			text({row.x,row.y,25,12},ml::torso(p) ? (rear ? "REAR" : "FRONT") : "ARMOR");
			text(ml::armorValueRect(p,rear),std::to_string(allocation[loc]),0xffffffff,9,2);
			for (bool plus : {false,true}) {
				const auto b = ml::stepperRect(p,rear,plus);
				const bool can = editable && (plus ? mc2::armor::available(allocation,loc,cap,pool)>0 : allocation[loc]>0);
				const bool hover = b.contains(static_cast<float>(userInput->getMouseX()),static_cast<float>(userInput->getMouseY()));
				{ const auto sb = screen(b); mc2::chrome::button({sb.x,sb.y,sb.w,sb.h},{can && hover,false,!can}); }
				const auto color = can ? 0xffffb04a : 0xff805830;
				fill({b.x+3,b.y+5,5,1},color);
				if (plus) fill({b.x+5,b.y+3,1,5},color);
			}
		}
		const float statY = r.y+(ml::torso(p) ? 38.f : 25.f);
		text({r.x+3,statY,r.w-6,10},"AVL "+std::to_string(mc2::armor::available(allocation,p,cap,pool)));
		text({r.x+3,statY+10,r.w-6,10},"STRUCTURE "+std::to_string(pVariant->getChassis()->structure[p]));
		std::vector<LocItem> items; gatherPanelItems(pVariant,p,items);
		const int count = static_cast<int>(items.size());
		const int first = ml::clampScroll(count,s_locView.scroll[p],p);
		const int empty = static_cast<int>(std::count_if(items.begin(), items.end(), [](const auto& item) { return item.label && std::string_view(item.label) == "- empty -"; }));
		const std::string equipment = pc && pVariant->getChassis()->getLocationLayout()
			? std::format("SLOTS {}/{}", count-empty, count) : "EQUIPPED";
		text({r.x+3,r.y+ml::equipmentY(p)-10,50,10},equipment,0xffa0b0c0,8.3f);
		// Existing package mount assignment, displayed in the equipment header.
		float bx = r.x+53;
		const auto& layout = pVariant->getChassis()->getLocationLayout();
		if (pc && layout) for (const auto& hp : layout->locations[p].hardpoints) {
			if (bx >= r.x+r.w-25) break;
			const bool used = std::any_of(layoutRecord.items.begin(), layoutRecord.items.end(), [&](const auto& item) {
				return item.location == p && item.hardpoint == hp.key;
			});
			fill({bx,r.y+ml::equipmentY(p)-10,8,8},used ? 0xffb07020 : 0xff2a7a4a);
			const char* letter = hp.mask & mc2pkg::Energy ? "E" : hp.mask & mc2pkg::Ballistic ? "B" : "M";
			text({bx,r.y+ml::equipmentY(p)-10,8,8},letter,0xffffffff,7,2); bx+=9;
		}
		else if (pc) for (size_t k=0; k<pc->hardpoints.size() && bx<r.x+r.w-25; ++k) {
			if (pc->hardpoints[k].location != ml::panelName(p)) continue;
			const bool used = std::find(mountOf.begin(),mountOf.end(),static_cast<int>(k)) != mountOf.end();
			fill({bx,r.y+ml::equipmentY(p)-10,8,8},used ? 0xffb07020 : 0xff2a7a4a);
			text({bx,r.y+ml::equipmentY(p)-10,8,8},mountLetter(pc->hardpoints[k].mount),0xffffffff,7,2); bx+=9;
		}
		if (count>ml::visibleRows(p)) for (bool down : {false,true}) {
			const auto sa = screen(ml::scrollArrowRect(p,down));
			mc2::chrome::arrow({sa.x,sa.y,sa.w,sa.h},down);
		}
		for (int row=0; row<ml::visibleRows(p) && first+row<count; ++row) {
			const auto rr = ml::itemRowRect(p,row,count);
			const auto& item = items[first+row];
			fill(rr,0xff20303c);
			if (!item.comp) { text({rr.x+2,rr.y,rr.w-4,rr.h},item.label,0xff808890); continue; }
			if (ml::isSelectedInstance(item.x,item.y,selI,selJ) && pSelectedComponent) fill(rr,0x802d6a8f);
			const bool culprit = layoutWarn && item.comp == comps[why.item] && item.x == placed[why.item].x && item.y == placed[why.item].y;
			if (culprit) {
				fill(rr,0x60a21600);
				if (rr.contains(static_cast<float>(userInput->getMouseX()),static_cast<float>(userInput->getMouseY()))) showDropRefusal("Layout warning: "+whyText);
			}
			std::uint32_t stripe = 0xff5a6a78;
			switch (item.comp->getType()) {
				case COMPONENT_FORM_WEAPON_ENERGY: case COMPONENT_FORM_WEAPON: stripe=0xffb07020; break;
				case COMPONENT_FORM_WEAPON_BALLISTIC: stripe=0xff2a7a4a; break;
				case COMPONENT_FORM_WEAPON_MISSILE: stripe=0xffa21600; break;
				case COMPONENT_FORM_HEATSINK: stripe=0xff005392; break;
				default: break;
			}
			fill({rr.x,rr.y,2,rr.h-1},stripe);
			text({rr.x+4,rr.y,rr.w-27,rr.h},item.comp->getName(),0xffe8eef4);
			char weight[24]; std::snprintf(weight,sizeof weight,"%.1ft",static_cast<double>(item.comp->getWeight()));
			text({rr.x+rr.w-23,rr.y,22,rr.h},weight,0xffa0b0c0,8.3f,2);
		}
	}
	const auto r = ml::summaryRect(); fill(r,0xe8101820); frame(r);
	text({r.x+3,r.y+2,r.w-6,11},varName,0xffffffff,9);
	text({r.x+3,r.y+14,r.w-6,10},"COST "+std::to_string(pVariant->getCost()));
	text({r.x+3,r.y+24,r.w-6,10},"ARMOR "+std::to_string(mc2::armor::total(allocation))+" / "+std::to_string(pool));
	const int unallocated = std::max(0,pool-mc2::armor::total(allocation));
	text({r.x+3,r.y+34,r.w-6,10},"UNALLOCATED "+std::to_string(unallocated));
	const bool touched = ml::showLayoutArmorWarnings(pVariant->locationRecord().edited,pVariant->hasExplicitArmor());
	const std::string warning = touched && !pVariant->getChassis()->armorEditable ? "ARMOR DISPLAY-ONLY" : ml::overweight(pc != nullptr,mc2pkg::massUsed(placed),pc ? pc->payload : 0.f) ? "OVERWEIGHT" : tooManyAmmoKinds(comps) ? "TOO MANY AMMO TYPES" :
		pVariant->getHeat()>pVariant->getMaxHeat() ? "TOO HOT" : touched && pVariant->isLayoutGrandfathered() ? "LAYOUT WARNING" : touched && unallocated ? "UNALLOCATED ARMOR " + std::to_string(unallocated) : "READY";
	if (warning == "LAYOUT WARNING") {
		// The cause and the save consequence, in the 3 free rows (the box is one 8pt line wide).
		const bool saveBlocked = !mc2pkg::canSaveLocationVariant(layoutRecord);
		const std::string cause = layoutWarn ? std::string(comps[why.item]->getName())+": "+mc2pkg::verdictText(why.verdict)+" ("+mc2pkg::locationShortName(why.location)+")" : "item count mismatch";
		text({r.x+3,r.y+46,r.w-6,10},warning,0xffa21600,8.3f);
		text({r.x+3,r.y+55,r.w-6,9},cause,0xffff6a50,8.3f);
		if (saveBlocked) text({r.x+3,r.y+63,r.w-6,9},"Cannot save this layout",0xffff6a50,8.3f);
	} else text({r.x+3,r.y+57,r.w-6,12},warning,warning=="READY" ? 0xffc8e100 : 0xffa21600,8.3f);
	const auto strip = ml::panelRect(ml::kDoll); fill(strip,0xe8101820);
	int special = 0; for (const auto& item : placed) if (item.x<0 || item.y<0) ++special;
	// Package chassis: PAYLOAD = placed components (incl. armor plating) vs tonnage minus empty mass.
	// Stock: EQUIPMENT = placed components only; TOTAL adds the chassis base mass and is what OVERWEIGHT tests.
	char mass[112]; int mn = pc ? std::snprintf(mass,sizeof mass,"PAYLOAD %.1f / %.1f t",static_cast<double>(mc2pkg::massUsed(placed)),static_cast<double>(pc->payload))
		: std::snprintf(mass,sizeof mass,"EQUIPMENT %.1f t",static_cast<double>(mc2pkg::massUsed(placed)));
	if (mn > 0 && addPreview.on && addPreview.weight != static_cast<float>(pVariant->getWeight()))
		std::snprintf(mass+mn,sizeof mass-mn," | TOTAL %.1f > %.1f / %.1f t",static_cast<double>(pVariant->getWeight()),static_cast<double>(addPreview.weight),static_cast<double>(pVariant->getMaxWeight()));
	else if (mn > 0) std::snprintf(mass+mn,sizeof mass-mn," | TOTAL %.1f / %.1f t",static_cast<double>(pVariant->getWeight()),static_cast<double>(pVariant->getMaxWeight()));
	text(strip,std::string(mass)+(special ? " | "+std::to_string(special)+" special: CLASSIC" : ""),0xffffd060,9,2);
	text({240,491,50,15},std::format("{}/{}",mc2::armor::total(allocation),pool),0xffc66600,11);	// beside the armor and heat icons
	text({240,509,70,15},addPreview.on ? std::format("{}>{}/{}",pVariant->getHeat(),addPreview.heat,addPreview.maxHeat) : std::format("{}/{}",pVariant->getHeat(),pVariant->getMaxHeat()),0xffc66600,11);
}
