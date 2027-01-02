#ifndef LOGISTICSDATA_H
#define LOGISTICSDATA_H
/*************************************************************************************************\
LogisticsData.h			: Interface for the LogisticsData component.  This thing holds the inventory
							lists and the component lists
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include <string_view>
#include "mc2_czstring.h"
#include <expected>
#include <optional>
#include <utility>
#include "inventory_restore.h"
#include <functional>
#include"stuff/stuff.hpp"
#include <string>
#include <vector>
#include <deque>
#include <memory>
#include "prewarm.h"
#include "economy_rules.h"
#include "call_in_rp.h"
#include "campaign_economy.h"
#include "career_state.h"
#include "career_zones.h"
#include "career_content.h"
#include "career_launch.h"
#include "career_trip.h"
#include "career_repair.h"
#include "career_salvage.h"
#include <set>
namespace mc2::rules { struct GameRules; }

#include"logisticsmech.h"
#include"logisticscomponent.h"
#include"logisticspilot.h"

class FitIniFile;
class LogisticsMissionInfo;
class PacketFile;

// A new member is not done until it is (1) written by save, (2) read by load, (3) cleared by resetCampaignRoster() or init() for a new
// campaign, and (4) in the field table test (tests/unit/test_career_scenarios.cpp). A member that is derived from others says so here and is in none of the four.
class LogisticsData
{

public:
    mc2::career::State career; // Preview company; existing pilots/inventory remain logistics-owned.
    std::optional<mc2::career::Trip> careerTrip;   // set = the company is at home in its save while a pack's map is played (career_trip.h)
    bool hubSaveFailed = false;   // the last hub transaction stands in memory but its autosave did not write
    std::optional<std::size_t> starterFailedSig; // roster facts of the last starter grant that found nothing to seat (never saved)
    std::string careerRaw;     // A [Career] block this build could not read, kept verbatim so the next save does not destroy it.
    bool campaignChosen = false; // chosenCampaign()
    mc2::extra::State extra;   // [CampaignExtra] of the save: stock, last bonus (campaign_extra.h)
    bool careerRawLost = false; // The loaded save had one too large to keep: saves are refused rather than drop it (career_archive.h).

	struct Building;

	LogisticsData();
	~LogisticsData();
	void			init();
	void			initFast();
	// Null trigger means an unspecified diagnostic source.
	void			ensureMechBayDataLoaded(mc2::czstring trigger = nullptr);
	void			prepareMechBayData();   // the main menu stands: starts Phase B, which the menu pumps in small steps (no-op when started or done)
	bool			mechBayDataReady() const;   // the mech and price tables are complete (no accessor builds them)

	bool			rpJustAdded;

	static LogisticsData*		instance;

	std::optional<std::reference_wrapper<LogisticsComponent>> getComponent( int componentID );
	LogisticsPilot*		getPilot( int pilotID );
	// Nullable lookup names retain their historical null-as-empty contract.
	std::optional<std::reference_wrapper<LogisticsPilot>> getPilot( mc2::czstring pilotName );
	LogisticsPilot* getPilotByFileName( std::string_view fileName );
	int					getPilotCount();
	int					getPilots( LogisticsPilot**, long& count );
	std::optional<std::reference_wrapper<const std::string>> getBestPilot( long mechWeight );
	bool				gotPilotsLeft();

	void				setPilotUnused( mc2::czstring pPilot );

	int					getVariantsInInventory( LogisticsVariant* pVar, bool bIncludeForceGroup );
	int					getPlayerVariantNames( const char**, int& count );
	int					getChassisVariants( const LogisticsChassis* pChassis, LogisticsVariant** pVar, int& count );
	
	std::optional<std::reference_wrapper<LogisticsVariant>> getVariant( int ID );
	std::optional<std::reference_wrapper<LogisticsVariant>> getVariant( mc2::czstring mechName );
	std::optional<std::reference_wrapper<LogisticsVariant>> getVariant( mc2::czstring pCSVFileNaem, int VariantNum );
	std::expected<void, int> removeVariant( mc2::czstring varName );


	std::optional<std::reference_wrapper<LogisticsMech>> getMech( int ID );
	// Null pilotName selects an unpiloted mech; MechName null means empty.
	std::optional<std::reference_wrapper<LogisticsMech>> getMech( mc2::czstring MechName, mc2::czstring pilotName );
	std::optional<std::reference_wrapper<LogisticsMech>> getMechWithoutForceGroup( LogisticsMech* clone );

	void				addMechToInventory( LogisticsVariant* pVar, LogisticsPilot* pPilot, int ForceGrup,
											bool bSubtractPts = 0);




	int createInstanceID( LogisticsVariant* pVar );
	std::optional<std::reference_wrapper<LogisticsPilot>> getFirstAvailablePilot();
	// VEHICLE-AUTO-PILOT-1: a deployed vehicle/support unit auto-gets a standard
	// vehicle pilot so it satisfies the launch pilot-requirement without consuming a
	// roster mech-pilot. isVehicleUnit() = object class != BATTLEMECH; getVehiclePilot()
	// returns a shared, hidden-from-roster (setAvailable(false)) standard vehicle pilot.
	bool				isVehicleUnit( class LogisticsMech* pMech );
	LogisticsPilot*		getVehiclePilot();
	// A snapshot of the pointers, taken by value: a caller may sell and delete from the live inventory while it walks its copy.
	using MechList = std::vector<LogisticsMech*>;
	MechList			getForceGroup();
	MechList			getInventory();


	void				removeMechsInForceGroup(); // takes mechs that are in the force group out of the inventory
	void				addMechToInventory( LogisticsVariant* pVar,
											int addToForceGroup, LogisticsPilot*,
											unsigned long color1 = 0xffffffff, 
											unsigned long color2 = 0xffffffff,
											unsigned long color3 = 0xffffffff);
	void				removeMechFromInventory( mc2::czstring mechName, mc2::czstring pilotName );

	std::expected<void, int> addMechToForceGroup( LogisticsMech* pMech, int slot );
	std::expected<void, int> removeMechFromForceGroup( LogisticsMech* pMech, bool bRemovePilot );
	std::expected<void, int> removeMechFromForceGroup( int slot );

	bool				canAddMechToForceGroup( LogisticsMech* pMech );
	// Salvaged ground vehicles and infantry are held in a stockpile, never in the mech inventory (owner 11-27).
	void stockVehicle( LogisticsVariant* pVar );
	LogisticsVariant* variantOfFile( std::string_view stem, int number );	// number-th variant of a chassis file, else its first; null = no such file
	LogisticsVariant* variantByFitID( long fitID, bool vehicle );
	LogisticsVariant* vehicleVariantByFitID( long fitID ) { return variantByFitID( fitID, true ); }
	int vehiclesInInventory() const;
	// Foot infantry the running campaign does not sell itself (mc2::rules::footHidden): never listed, stocked or deployed. It stays in the save.
	bool footHidden( const LogisticsVariant* pVar ) const;
	// True when one of the campaign's own purchase files ([Mechs]) names the variant's chassis.
	bool campaignSells( const LogisticsVariant* pVar ) const;
	const mc2::rules::VehicleStockpile& vehicleStockpile() const { return vehicleStock; }
	bool canAddWeapon(LogisticsComponent* component);
	bool hasRecoveredWeapon(LogisticsComponent* component);
	bool settleWeaponSupply(LogisticsVariant* target, bool commit);
	const char* mechLabSaveRefusal() const;


	long				save( FitIniFile& file, bool afterMission = false );
	std::expected<void, long> load( FitIniFile& file );
	static std::expected<void, long> validateCampaignSave(FitIniFile& file);
	static std::expected<void, long> preflightModCampaignSave(FitIniFile& file);
	// A quickload's check before the running mission is torn down: the saved custom variants read against the live catalogue into
	// throwaway lists. A save that needs a catalogue rebuild is checked by preflightModCampaignSave instead.
	static std::expected<void, long> probeSavedVariants(FitIniFile& file);

	// Game rules of the running campaign / skirmish (code/game_rules.h). Editable between missions; the next mission start publishes the
	// snapshot mc2::rules::current(). There is no campaign dirty flag: the next save carries the new rules.
	const mc2::rules::GameRules& rules() const;
	bool                hasCampaignRules() const { return missionInfo != nullptr; }
	void				setRules( const mc2::rules::GameRules& r );
	// Publishes rules() (defaults in multiplayer) as mc2::rules::current(); called at mission start and after an in-mission save is restored.
	void				publishRules() const;

	void				setResourcePoints(long rp) {resourcePoints = rp; rpJustAdded = 0;}
	int					getResourcePoints() { return resourcePoints; }
	void				addResourcePoints( int amount ){ resourcePoints+= amount; rpJustAdded = true;}
	void				decrementResourcePoints( int amount ){ resourcePoints -= amount; }

	int					getCBills();
	void				addCBills( int amount );
	void				decrementCBills( int amount );

	// Campaign economy of the Magic builds (MCO fees and pilot hiring, MC2X/MCO RP <-> C-Bills); code/campaign_economy.h has the rules.
	// The profile is empty for the stock campaign and every campaign that does not declare it, so nothing below changes their play.
	mc2::economy::Profile economyProfile() const;
	long				projectedSalaries();        // of the current force group
	long				projectedMaintenance();
	std::vector<LogisticsPilot*> hirablePilots();    // pool pilots not on offer this mission, not yet hired
	long				hireCostOf( const LogisticsPilot& pilot ) const;
	std::optional<long>	hirePilot( LogisticsPilot& pilot );   // the cost paid; nullopt when not affordable or not hirable
	long				sellResourcePoints();       // all RP -> C-Bills; returns the C-Bills gained
	long				buyResourcePoints();        // one chunk of C-Bills -> RP at the penalty rate; returns the RP gained
	mc2::economy::RpLedger rpLedger;            // in-mission RP exchange, committed on a win and discarded otherwise
	mc2::economy::ScriptMoney scriptMoney;      // a script-held SaveExtra mission's addmoney: paid once on a win, 0 at a mission start and after a loss; saved only by an in-mission save
	bool				addScriptMoney( long amount );   // false: this mission's addmoney is not held back (the caller adds RP as before)
	long				pendingSalaries = 0, pendingMaintenance = 0;   // deployed mission's fees, settled in setMissionCompleted
	long long objectivePayment = 0; // last win, after per-objective scaling, including hidden rewards
	std::set<std::string> hiredPilots;

	int					comparePilots( LogisticsPilot* p1, LogisticsPilot* p2, long weight );
	int					getCurrentDropWeight() const;
	int					getMaxDropWeight() const;
	int					getPlaces() const;	// units the current mission takes
	bool				isOverDropLimit() const;
	int					getDropWeightPurchases() const;
	long				getDropWeightPrice() const;		// C-Bills for the next +5 t
	bool				buyDropWeight();					// false when it cannot be afforded
	bool				canRefundDropWeight() const;		// something bought AND the lance fits the limit without the last step
	long				refundDropWeight();					// -5 T: undo the last step bought, refund what it cost; returns the C-Bills (0 = refused)

	std::expected<void, long> loadMech( FitIniFile& file, int& count, long entry );

	// A saved variant whose loadout changed on load because the chassis layout moved on (code/mechlab_loc_layout.h
	// migrateLoadout). `refund` is the C-bills credited for the dropped components (cost x owned mechs of the variant).
	struct LayoutNote
	{
		LogisticsVariant*								variant = nullptr;
		std::string										name;
		std::string										chassis;
		int												layoutRev = 1;
		LogisticsVariant::LoadoutReport					report;
		long											mechs = 0;
		long											refund = 0;
		std::string										replacedWith;   // set when the saved variant no longer exists and the mech moved to this designer variant
	};
	// The notes of the last load()/loadVariant, handed out once (the mech lab shows them on entry).
	std::vector<LayoutNote>	takeLayoutNotes() { return std::move( layoutNotes ); }
	// The one-line notice of a load that restored mechs with changes (stock loadout, or a mech that could not come back), handed out once.
	std::string				takeLoadNotice() { return std::exchange( loadNotice, std::string() ); }
	// A mission start that could not deploy some force-group mechs: the mech bay shows this line once when the player is back.
	void					setLoadNotice( std::string notice ) { loadNotice = std::move( notice ); }
	// After a rules-switch load (rules_switch.h): the player-visible line for what the switch removed, moved and refunded.
	void					noteRulesSwitch();

	void				setMissionCompleted();
	long				updateAvailability();

	// 1196: after a lost mission of a mod's campaign the player may go on to the next mission. maySkipLostMission says whether the question is
	// offered (never in the stock campaigns, a solo mission, a career, a match, or for the last mission); skipLostMission marks the mission
	// complete without any pay (no objective or mission money, no bonus parts, no salvage, no settlement of pilots and mechs) and the campaign
	// save notes the skip. False = refused, nothing changed.
	bool				maySkipLostMission() const;
	bool				skipLostMission();
	void				markPurchaseFilesAtMissionStart();	// Mission::init: what a skip takes back is what the mission's objectives add after this

	// Front-end screen state capture: emits a "LOGISTICS" diagnostic-trace event
	// (MCP-readable) with the current screen + bay/purchase/loadout/launch state
	// (purchasable mechs, inventory, force group, pilots, CB/RP, drop weight,
	// mission info). Self-gates on the LOGISTICS diag tag being enabled.
	// Null screenName is emitted as an empty diagnostic label.
	void				dumpFrontEndState( mc2::czstring screenName );

	const std::string&	getCurrentMission() const;
	const std::string&	getLastMission() const;
	void				setSingleMission( mc2::czstring pName, const mc2::rules::GameRules* rules = nullptr );   // rules: what the mission plays under (default options.cfg)
	bool				isSingleMission();
	bool				startedAsSolo();	// the pause menu's question: a solo mission, not a campaign of one mission
	std::optional<long> getCurrentMissionTune();
	// The text getters below return a copy; an empty string means "there is none" (logisticsmissioninfo.h).
	std::string			getCurrentABLScript() const;
	long 				getCurrentMissionId();

	void				clearInventory();

	int					getPurchasableMechs( LogisticsVariant**, int& count );
	std::expected<void, int> canPurchaseMech( LogisticsVariant* pVar );
	// Rules of an original that MC2 does not have (campaign_extra.cpp); without the campaign's switches they change nothing.
	bool				inStock( const LogisticsVariant* v ) const;
	long				dropBonus() const;
	long				repairCost( const LogisticsMech& mech ) const;
	long long			repairAll();	// 0 = every damaged unit repaired; else the whole price, which the money does not cover (nothing changed)
	bool				repair( LogisticsMech& mech, std::string_view system = {}, int percent = 100 );	// false = too expensive
	bool				saveExtra( FitIniFile& file );
	void				readExtra( FitIniFile& file );
	void				applyExtra( const std::vector<LogisticsMech*>& entries );	// entries = the units by their number in the save
	void				addStock();
	// The company's part store (campaign rule PartStore, campaign_extra.cpp): a 'Mech takes what its weight allows; from/to null = the store.
	// The refusal as a sentence, empty = moved. Nothing moves on a refusal; the sum of store and 'Mech parts is the same before and after.
	bool				partsByWeight() const;
	void				giveStartParts();	// once: a new campaign and an older save get the campaign's StartParts
	std::string buyPart( long id );
	std::string tradeWeapon( int id, bool buy );
	std::string saveRefit( LogisticsMech* unit, LogisticsVariant& draft );
	std::string			movePart( LogisticsMech* from, LogisticsMech* to, int id, long slot );
	const LogisticsMissionInfo&	campaignInfo() const { return *missionInfo; }
	std::expected<void, int> purchaseMech( LogisticsVariant* pVar );
	std::expected<void, int> sellMech( LogisticsMech* pVar, bool playerSale = true );	// playerSale false: a roster rewrite (purchase cancel) that restores the units itself, so the last-unit rule does not apply
	int					getEncyclopediaMechs( const LogisticsVariant**, int& count );
	int					getHelicopters( const LogisticsVariant**, int& count );
	
	int					getVehicles( const LogisticsVehicle**, int& count );
	std::optional<std::reference_wrapper<LogisticsVehicle>> getVehicle( mc2::czstring pName );


	std::expected<void, int> setMechToModify( LogisticsMech* pVariant );
	LogisticsMech*		getMechToModify( ){ return currentlyModifiedMech; }
	std::expected<void, const char*> acceptMechModifications( mc2::czstring pNewVariantName );
	std::expected<void, int> cancelMechModfications();
	bool				canReplaceVariant( mc2::czstring name );
	bool				canDeleteVariant( mc2::czstring name );

	void				setCurrentMissionNum (long cMission);
	long				getCurrentMissionNum (void);

	int					getAvailableComponents( LogisticsComponent** pComps, int& maxCount );
	int					getAllComponents( LogisticsComponent** pComps, int& maxCount );
	std::string			getCurrentOperationFileName();
	std::string			getCurrentVideoFileName();
	std::string			getCurrentMissionDescription();
	int					getAvailableMissions( const char** missionNames, long& count );
	int					getCurrentMissions( const char** missionNames, long& count );
	int					missionPageCount() const;
	int					missionPageIndex() const;
	void				cycleMissionPage( int step );
	void				showPageOfCurrentMission();
	bool				getMissionAvailable( mc2::czstring missionName );
	std::string			getMissionPurchaseFile( mc2::czstring missionName ) const;
	std::string			getCurrentMissionFriendlyName( );
	std::string			getMissionFriendlyName( mc2::czstring missionName );
	long				getMaxTeams() const;
	long				getMaxPlayers() const;

	std::expected<void, const char*> acceptMechModificationsUseOldVariant( mc2::czstring name );

	const std::string&	getCampaignName() const;




	// Null or empty mission names are rejected by the mission-info boundary.
	std::expected<void, long> setCurrentMission( mc2::czstring missionName );
	// Cross-stage mission set for the headless boot driver (MC2_BOOT_TO_MISSION):
	// jump to any mission regardless of stage/progression, then updateAvailability.
	std::expected<void, long> setCurrentMissionAnyStage( mc2::czstring missionName );

	// false (and a logged error) when the campaign file is missing or unusable; missing file: no state change
	bool				startNewCampaign( mc2::czstring fileName = "campaign", bool ownStart = true, const mc2::rules::GameRules* rules = nullptr );
	// The campaign the player started or loaded on the mounted layers, as its file's stem; "" = none: a layer switch, a solo mission and
	// multiplayer drop it, and the career's own campaign is no choice.
	std::string			chosenCampaign() const;

	// Career (GAMEPLAY-18.5, B2; code/logisticsdata_career.cpp). The company plays a campaign: the mounted one in its own order, or the
	// career's own home campaign, whose slot takes one map after the other (item 1060). startCareer starts it the stock way, then every
	// contract launch picks a mission of that campaign, never the solo reset path, so pilots, mechs and C-bills
	// carry over between missions. Empty string = done; otherwise the reason it was refused (nothing changed). The rules are the
	// player's Game Rules, applied as the New Campaign menu path does (startNewCampaign, then setRules).
	// chosen: the campaign a CAMPAIGN company plays when the mounted mod brings several (mc2::career::groundFor).
	std::string			startCareer( std::string company, const mc2::rules::GameRules& rules,
							 mc2::career::Order order = mc2::career::Order::campaign, std::string_view chosen = {}, bool zones = false );   // random: GAMEPLAY-18.12; zones: an ALL MAPS company of War Zones
	std::vector<mc2::career::Contract> careerOffers();          // the contracts the company can pick now, best first
	std::vector<mc2::career::ZoneOffer> zoneOffers();           // War Zones company: the board of the zone it stands in, before qualification (strength, against, open until)
	bool				isHomeCampaign() const;                     // the running campaign is the career's own (data/campaign/mc2career.fit)
	std::expected<void, long> setContractMission( const std::string& missionName );   // home campaign only: this map becomes the current mission
	static std::string	quickSavePath();                            // the in-mission quick save's file: every career has its own
	bool				ensureCareerRoster();                       // a company that flies its own mechs and has none gets the starter lance; false = still none
	bool				careerBoardEntry();                         // hub, every board frame: the starter grant, retried only when the roster facts changed
	void				saveHubTransaction();                       // autosave after a successful hub transaction; sets hubSaveFailed
	mc2::career::Ground	careerGround() const;                       // the campaign and mod the running company's contracts belong to
	std::vector<mc2::career::Contract> homeOffers();             // careerOffers of an ALL MAPS company
	std::string			acceptCareerContract( const mc2::career::Contract& offer );   // freeze the picked offer and save it ("" = done)
	std::string			hubSavePath();                              // the file a hub transaction saves to
	std::string			careerSaveFile();                           // hubSavePath as the file on the disk
	std::string			cancelCareerContract();                     // drops a frozen, not yet launched contract back to the board
	std::string			launchCareerContract();                     // fresh qualify + launchRefusal, then setCurrentMission + career.launch
	mc2::career::RosterFacts careerRoster();                         // the logistics roster as ids (proof: a launch leaves it untouched)
	// GAMEPLAY-18.6 (B3). careerDebrief: Logistics::start(log_RESULTS) calls it for every single-player mission end; a deployed contract
	// goes to debrief (won only on its own mission). settleCareer pays the contract's own delta into the C-bills once and mirrors them.
	void				careerDebrief( bool won );
	void				careerDebriefSave();                        // after the mission end's pay and recovery: saves a career at debrief
	std::vector<mc2::career::MechDamage> careerMechDamage();          // GAMEPLAY-18.14: player BattleMech damage at mission end
	std::string			settleCareer();
	bool				autosaveCareerHub();                      // saves the career after a successful hub transaction (the hub menu cannot Save)
	std::string			travelCareer( std::string_view to );   // GAMEPLAY-18.10: jump between contracts; fee from the C-bills once
	std::vector<LogisticsPilot*> careerHirable();                    // GAMEPLAY-18.13: the campaign's Pilot Hire list, between contracts
	std::string			hireCareerPilot( std::string_view fileName );   // hirePilot (fee from the C-bills once), funds mirror
	// GAMEPLAY-18.15: the salvage economy between contracts (stockpiled vehicles, spare mechs); each sale paid once, funds mirror.
	std::vector<mc2::career::VehicleSale> careerVehicleSales();
	std::vector<LogisticsMech*> careerSpareMechs();
	std::string			sellCareerVehicle( std::string_view name );
	std::string			sellCareerMech( std::string_view variantName );
	// An in-session mod-layer switch: everything read from the old layers (components, pilots, variants, vehicles, buildings, the
	// campaign tree) is dropped and the front-end data loads again from the new ones. Every screen's pointer into it is stale after.
	void				reloadForModLayers();
	// Goes up each time the catalog is dropped. A list that holds pointers into it compares this before it uses them.
	static unsigned		catalogGeneration() { return s_catalogGeneration; }
	void				startMultiPlayer();
	void				setPurchaseFile( mc2::czstring fileName );

	std::optional<std::reference_wrapper<Building>> getBuilding( int nameID );
	int					getBuildings( Building** bdgs, int& count );

	bool				campaignOver();
	std::string			getCurrentBigVideo() const;
	std::string			getFinalVideo() const;

	bool				newMechsAvailable() { return bNewMechs; }
	bool				newPilotsAvailable() { return bNewPilots; }
	bool				newWeaponsAvailable() { return bNewWeapons; }

	void				setNewPilotsAcknowledged(){ bNewPilots = 0; }
	void				setNewWeaponsAcknowledged(){ bNewWeapons = 0; }
	void				setNewMechsAcknowledged(){ bNewMechs = 0; }

	// A null bonus filename is ignored.
	void				addNewBonusPurchaseFile( mc2::czstring pFileName );
	void				appendAvailability(mc2::czstring pFileName, bool* availableArray );

	bool				skipLogistics();
	void				setSkipLogistics(bool skip);
	bool				showChooseMission();
	bool				skipPilotReview();
	bool				skipSalvageScreen();
	bool				skipPurchasing();

	bool				canHaveSalavageCraft();
	bool				canHaveRepairTruck();
	bool				canHaveScoutCopter();
	bool				canHaveArtilleryPiece();
	bool				canHaveAirStrike();
	bool				canHaveSensorStrike();
	bool				canHaveMineLayer();

	bool				getVideoShown();
	void				setVideoShown();




	struct Building
	{
		long nameID;
		long weight;
		long encycloID;
		long componentIDs[4];
		char fileName[64];
		float scale;
	};




private:
	friend struct CareerScenarioHarness;   // tests/unit/test_career_scenarios.cpp reads and edits the roster the way a mission would

	bool		bNewMechs;
	bool		bNewPilots;
	bool		bNewWeapons;

	// The three by-value lists are APPEND-ONLY and filled once while the front-end data loads (initComponents, initPilots, addBuilding): an element address handed out
	// by &(*it) (getFirstAvailablePilot, the component and building arrays, LogisticsMech::setPilot) stays valid because std::deque never relocates its elements
	// on push_back / pop_back. Nothing erases from the middle. The only way to empty `pilots` is clearPilots(), which needs an empty inventory, because every mech
	// holds a LogisticsPilot* into it.
	using COMPONENT_LIST = std::deque<LogisticsComponent>;
	using PILOT_LIST = std::deque<LogisticsPilot>;
	// Owners preserve insertion order and stable pointee addresses; public lists are borrowed snapshots.
	using VARIANT_LIST = std::vector<std::unique_ptr<LogisticsVariant>>;
	using MECH_LIST = std::vector<std::unique_ptr<LogisticsMech>>;
	using VEHICLE_LIST = std::vector<std::unique_ptr<LogisticsVehicle>>;
	using BUILDING_LIST = std::deque<Building>;
	
	VARIANT_LIST									variants;
	MECH_LIST										inventory;
	mc2::rules::VehicleStockpile					vehicleStock;
	mutable std::string								campaignSoldKey;	// the purchase files campaignSoldStems was read from
	mutable std::set<std::string>					campaignSoldStems;
	COMPONENT_LIST									components;
	PILOT_LIST										pilots;
	VEHICLE_LIST									vehicles;
	BUILDING_LIST									buildings;
	
	// Explicitly destroyed with LogisticsData, before engine heaps shut down.
	std::unique_ptr<LogisticsPilot> vehiclePilot;
	bool vehiclePilotTried = false;
	std::unique_ptr<LogisticsMissionInfo>			missionInfo;

	// The mechs that were deployed in a mission, captured before they leave the inventory, so a mech that survives the mission can be put back by
	// its variant name even when the variants list no longer resolves that name (a mod-purchased variant). The variant is owned by the variants list.
	// The snapshot is cleared by removeMechsInForceGroup, which runs at every mission launch, so it never holds a variant of a campaign that was loaded over.
	struct DeployedMechSnapshot
	{
		std::string			variantName;
		std::string			pilotFile;   // the pilot the mech went out with: two mechs of one name are told apart by it
		LogisticsVariant*	pVariant = nullptr;
		long fitID = 0;
		bool recovered = false;
	};
	std::vector<DeployedMechSnapshot>				deployedMechSnapshot;
	void recoverDeployedVehicle(long fitID, bool survives, int& forceGroup);
	

	LogisticsMech*									currentlyModifiedMech;
	LogisticsVariant*								oldVariant;
	std::unique_ptr<LogisticsVariant> modifiedVariant;
	
	
	int												resourcePoints; // C-Bills for buying mechs
public:
	mc2::StrikeCounts strikes;
private:

	std::expected<void, long> loadVariant( FitIniFile& file );
	std::expected<void, long> readSavedVariants(FitIniFile& file, VARIANT_LIST& destination, std::vector<LayoutNote>& notes);
	std::string firstUnrestorableMech(FitIniFile& file, const VARIANT_LIST& savedVariants);   // "" = every owned mech comes back; else what missingPackName() takes
	std::expected<void, long> readSavedVariant(FitIniFile& file, VARIANT_LIST& destination, std::vector<LayoutNote>& notes);
	std::vector<LayoutNote>	layoutNotes;
	mc2::inventory_restore::Report restoreReport;   // what the last load() could not return as saved
	std::string				loadNotice;             // the player-visible line for it, handed out once


	

	// HELPERS
	void RegisterFunctions();
	void UnRegisterFunctions();

	void initComponents();
	// EQUIP-ADD-FILL-1 (S2): idempotent append of ADD-pass rows to `components`
	// (second consumer). Called from initComponents + updateAvailability.
	void appendEquipmentAddFillComponents();
	void initPilots();
	void clearPilots();   // empties `pilots`; the inventory must be empty first (see the list contract above)
	void initVariants();
	void initPhaseA();
	void startPhaseB();
	mc2::prewarm::Sequence loadPhaseB();
	mc2::prewarm::Sequence loadComponents();
	mc2::prewarm::Sequence loadPilots();
	mc2::prewarm::Sequence loadVariants();
	mc2::prewarm::Job m_phaseBJob;
	bool m_phaseAComplete = false;
	bool m_phaseBComplete = false;
	std::vector<std::string> savedChassisWanted;	// chassis stems a loading save owns: the catalog offers them even without Purchase All
	static inline unsigned s_catalogGeneration = 0;
	mc2::inventory_restore::CatalogBuild catalogBuild;	// what the catalog was built with (loadVariants)
	std::optional<bool> savePurchaseAll;	// during a load: Purchase All of the save, whose rules are not published yet
	static bool purchaseAllNow();	// Purchase All of the published rules, before the first publish the launcher's switch

	void addVehicle( long fitID, PacketFile& objectFile, float scale, long nameID = 0, std::string_view csvName = {}, std::string_view freeName = {} );
	bool openLooseChassisFit( FitIniFile& file, std::string_view csvName ) const;
	std::expected<void, int> addBuilding( long fitID, PacketFile& objectFile, float scale, std::string_view csvName = {} );
	void clearVariants();
	void resetCampaignRoster();   // inventory, pilots, player variants, deploy snapshot and layout notes back to the cold-start set




	

};


//*************************************************************************************************
#endif  // end of file ( LogisticsData.h )
