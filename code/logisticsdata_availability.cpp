#include "game_rules.h"
#include "utils/mc2log.h"
// LogisticsData: updateAvailability, the front-end state dump and the availability append.
// Declared in the class headers; shared names in logisticsdata_internal.h.
#include "logisticsdata_internal.h"
#include "campaign_shell.h"
#include "mc2fmt.h"
#include "mc2str.h"
#include "package_chassis.h"
#include "purchase_catalog.h"
#include "unitprofile.h"
#include "equipment_registry.h"
#include <filesystem>
#include "vfs.h"

#include <format>
#include <string>
#include <vector>

std::string mc2purchase::chassisSource(std::string_view csvPath)
{
	const auto* package = packageChassisByStem(std::filesystem::path(csvPath).stem().string());
	const char* owner = LookupModOwner(std::string(csvPath).c_str());
	return source(package ? package->modId : std::string_view{}, owner ? owner : "");
}

const mc2purchase::UnitTable& mc2purchase::unitTable()
{
	static UnitTable table;
	static uint64_t seen = ~0ull;
	if ( seen == mc2::vfs::generation() ) return table;
	seen = mc2::vfs::generation();
	table = {};
	FitIniFile file;
	if ( file.open("data/defs/purchase/unlocks.fit") != NO_ERR ) return table;
	// Unit<n> names the stem in every block; the second key is the block's value (Mission, Icon) or absent (NotForSale).
	const auto rows = [&](std::string_view block, std::string_view value, auto add) {
		if ( file.seekBlock(std::string(block).c_str()) != NO_ERR ) return;
		for ( int i = 0; ; ++i ) {
			char key[32], stem[256];
			mc2::fmt::to_buf(key, "Unit{:d}", i);
			if ( file.readIdString(key, stem, sizeof(stem)) != NO_ERR ) break;
			long number = 0;
			if ( !value.empty() ) {
				mc2::fmt::to_buf(key, "{}{:d}", std::string(value), i);
				if ( file.readIdLong(key, number) != NO_ERR ) continue;
			}
			add(std::string(stem), number);
		}
	};
	rows("Unlocks", "Mission", [&](std::string stem, long mission) { table.unlocks.push_back({std::move(stem), mission}); });
	rows("Vehicles", "Icon", [&](std::string stem, long icon) { table.vehicles.push_back({std::move(stem), icon}); });
	rows("NotForSale", "", [&](std::string stem, long) { table.notForSale.push_back(std::move(stem)); });
	return table;
}

namespace {
mc2::shell::NamedVariants namedVariants( FitIniFile& file )
{
	mc2::shell::NamedVariants named;
	char name[256];
	if ( NO_ERR != file.seekBlock( "Variants" ) ) return named;
	for ( int i = 0; NO_ERR == file.readIdString( std::format( "Variant{}", i ).c_str(), name, sizeof( name ) - 1 ); ++i ) named.names.emplace_back( name );
	return named;
}
}

long LogisticsData::updateAvailability()
{



	bNewWeapons = 0;

	// Existing launcher sandbox option: all loaded chassis and components.
	const bool s_purchaseAll = mc2::rules::campaignToggle("@purchase-all", mc2::gate::get<"MC2_PURCHASE_ALL">());

	std::string purchaseFileName = mc2::str::ascii_lower( missionInfo->getCurrentPurchaseFile() );

	if ( purchaseFileName.empty() )
	{
		purchaseFileName = std::string( missionPath ) + "purchase.fit";
	}

	int oldMechAvailableCount= 0;
	int newMechAvailableCount = 0;
	int oldPilotAvailableCount = 0;
	int newPilotAvailableCount= 0;
	for (auto & pilot : pilots)
	{
		if ( pilot.bAvailable )
			oldPilotAvailableCount++;

		pilot.setAvailable( 0 );
	}


	FitIniFile file;
	const bool purchaseFileOpened = NO_ERR == file.open( purchaseFileName.c_str() );
	if ( !purchaseFileOpened )
		MC2_LOG(Io, Error, "campaign: purchase file {} cannot be opened; playing with an empty shop", purchaseFileName);

	// Master-list additions can arrive after component initialization.
	appendEquipmentAddFillComponents();

	bool available[255];
	memset( available, 0, sizeof( bool ) * 255 );

	bool onlyThese = false;	// the campaign sells what its files list and nothing beside it
	if ( purchaseFileOpened && NO_ERR == file.seekBlock( "Mechs" ) )
		file.readIdBoolean( "OnlyThese", onlyThese );

	if ( purchaseFileOpened )
	{
		long result = file.seekBlock( "Components" );
		if ( result != NO_ERR )
		{
			Assert( 0, 0, "No components in the purchase file" );
		}
	}

	char tmp[32];
	long component;

	bool bAll = 0;
	if ( purchaseFileOpened )
		file.readIdBoolean( "AllComponents", bAll );
	if ( s_purchaseAll && !onlyThese )
		bAll = true;   // MC2_PURCHASE_ALL: unlock all components/weapons (mechs stay file-bounded)
	for ( int i = 0; i < 255; i++ )
	{
		if ( bAll )
			available[i] = 1;
		else if ( purchaseFileOpened )
		{
			mc2::fmt::to_buf(tmp, "Component{:d}", mc2::fmt::as_i32(i));
			if ( NO_ERR != file.readIdLong( tmp, component ) )
				break;

			if ( component >= 0 && component < 255 )
				available[component] = 1;
		}
		else
			break;
	}

	for (auto & component : components)
	{
		if ( (component.getID() >= 0 && component.getID() < 255 && available[component.getID()]) || bAll )
		{
			if ( !component.isAvailable() )
				bNewWeapons = true;
			component.setAvailable( 1 );
		}
	}

	long count = 0;
	missionInfo->getAdditionalPurachaseFiles( nullptr, count );
	std::vector<const char*> pFileNames( static_cast<size_t>( count > 0 ? count : 0 ) );
	missionInfo->getAdditionalPurachaseFiles( pFileNames.data(), count );


	for (auto & variant : variants)
	{
		if ( variant->isAvailable()  && !(variant->getID() >> 16 ))
			oldMechAvailableCount++;
		variant->setAvailable(0);
		variant->named = false;
	}

	for (long i = 0; i < count; i++ )
	{
		appendAvailability( pFileNames[static_cast<size_t>( i )], available );
	}

	// Purchase-all includes each campaign mission's pilots and chassis, so the
	// roster remains bounded by campaign content.
	if ( s_purchaseAll )
	{
		const char* allPF[1024];
		long pfCount = 1024;
		missionInfo->getAllPurchaseFiles( allPF, pfCount );
		for ( long i = 0; i < pfCount && i < 1024; i++ )
			appendAvailability( allPF[i], available );
	}

	// Explicit equipment availability also permits variants that use those components.
	{
		size_t enableWireForced = applyEquipmentEnableWireIfEnabled( available, 255 );
		if ( enableWireForced > 0 )
		{
			for (auto & component : components)
			{
				if ( component.getID() >= 0 && component.getID() < 255 && available[component.getID()] && !component.isAvailable() )
				{
					bNewWeapons = true;
					component.setAvailable( 1 );
				}
			}
		}
	}

	for (auto & component : components)
	{
		if ( component.getID() < 0 || component.getID() >= 255 || !available[component.getID()]  )
		{
			component.setAvailable( 0 );
		}
	}



	char chassisFileName[255];
	long componentArray[255];
	long componentCount;

	mc2::shell::NamedVariants named;
	if ( purchaseFileOpened )
		named = namedVariants( file );
	if ( purchaseFileOpened )
		file.seekBlock( "Mechs" );
	for (int i = 0; purchaseFileOpened && i < 255; i++ )
	{
		mc2::fmt::to_buf(tmp, "Mech{:d}", mc2::fmt::as_i32(i));
		if ( NO_ERR != file.readIdString( tmp, chassisFileName, 254 ) )
			break;

		for (auto & variant : variants)
		{
			const std::string& mechName = variant->getFileName();
			char realName[1024];
			_splitpath( mechName.c_str(), nullptr, nullptr, realName, nullptr );
			if ( S_stricmp( realName, chassisFileName ) == 0 && named.sells( *variant, variants ) )
			{
				componentCount = 255;
				bool bRight = true;
				variant->getComponents( componentCount, componentArray );
				for ( int i = 0; i < componentCount; i++ )
				{
					// isAvailable, as in appendAvailability: sensors, ECM and probe are never in a purchase file and always count as available.
					LogisticsComponent* pComp = getComponent(componentArray[i]).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
					if ( !pComp || !mc2purchase::partSellable( pComp->isAvailable(), pComp->isAmmo() ) ) // unavailable componets
					{
						MC2_LOG(Ui, Info, "[PURCHASE_HIDDEN] {} not sold: part {:d} {} is not in the purchase file", mc2::fmt::safe(variant->getName().c_str()), mc2::fmt::as_i32(componentArray[i]), mc2::fmt::safe(pComp ? pComp->getName() : "(no such part)"));
						bRight= false;
						break;
					}
				}

				if ( bRight )
				{
					named.mark( *variant );
					variant->setAvailable( true );

					if (  !(variant->getID() >> 16 ) )
						newMechAvailableCount++;
				}
			}
		}
	}

	// Stock additions follow the purchase-file mission; a community campaign adds pack mechs only with Purchase All.
	// The running campaign's own file names its source, not the menu's present mod choice.
	const auto& unlocks = mc2purchase::unitTable().unlocks;
	const int purchaseMission = mc2purchase::missionNumber(purchaseFileName);
	// A solo mission has no campaign file: its purchase file names the source.
	const std::string& campaignFile = getCampaignName();
	const bool stockCampaign = LookupModOwner( ( campaignFile.empty() ? purchaseFileName : campaignFile ).c_str() ) == nullptr;
	for (auto & variant : variants)
	{
		const auto stem = std::filesystem::path(variant->getFileName()).stem().string();
		variant->authored = variant->isAvailable();
		if ( variant->isAvailable() || !mc2purchase::supplementalSold(stem,
			!mc2purchase::chassisSource(variant->getFileName()).empty(), purchaseMission, unlocks,
			stockCampaign, s_purchaseAll, onlyThese) )
			continue;
		variant->setAvailable( true );
		if ( !(variant->getID() >> 16) )
			newMechAvailableCount++;
	}

	addStock();
	if ( newMechAvailableCount != oldMechAvailableCount )
		bNewMechs = true;
	else
		bNewMechs = false;

	char pilotName[255];
	if ( purchaseFileOpened )
		file.seekBlock( "Pilots" );
	for (int i = 0; purchaseFileOpened && i < 255; i++ )
	{
		mc2::fmt::to_buf(tmp, "Pilot{:d}", mc2::fmt::as_i32(i));
		if ( NO_ERR != file.readIdString( tmp, pilotName, 254 ) )
			break;

		// The purchase file names a pilot in its own case (PMWChopper) and the pilot FIT is lower case (pmwchopper): the match ignores ASCII case.
		const std::string pilotKey = mc2::str::from_c( pilotName );
		for (auto & pilot : pilots)
		{
			if ( mc2::str::iequals( pilot.getFileName(), pilotKey ) )
			{
				pilot.setAvailable( true );
			}

		}
	}

	for (auto & pilot : pilots)
	{
		// A pilot hired from the pool (MCO) stays on the roster whatever the purchase file lists.
		if ( hiredPilots.contains( pilot.getFileName() ) )
			pilot.setAvailable( true );
		if ( pilot.bAvailable )
			newPilotAvailableCount++;
	}


	if ( oldPilotAvailableCount != newPilotAvailableCount && newPilotAvailableCount > oldPilotAvailableCount )
		bNewPilots = true;
	else
		bNewPilots = 0;


	if (auto* observation = objectiveObservation()) { observation->Finish(); }
	return 0;

}

//*****************************************************************************
// Front-end screen state capture (MCP-readable LOGISTICS diagnostic event).
// One hook in MissionBegin::update keyed on the current screen drives this for
// every front-end screen: campaign select, briefing, mech bay, purchase,
// loadout (mech lab), and the pilot/launch screen. Self-gates on the LOGISTICS
// diag tag so it costs nothing unless explicitly enabled (MC2_DIAG_TAGS).
//*****************************************************************************
void LogisticsData::dumpFrontEndState( mc2::czstring screenName )
{
	if ( !mc2_diag::tagEnabled( "LOGISTICS" ) )
		return;

	static uint64_t s_dumpSeq = 0;
	++s_dumpSeq;

	// Null inputs are empty; non-null inputs must be NUL-terminated.
	auto esc = []( mc2::czstring s ) -> std::string {
		std::string o;
		if ( !s ) return o;
		for ( const char* p = s; *p; ++p ) {
			char c = *p;
			if ( c == '"' || c == '\\' ) { o.push_back( '\\' ); o.push_back( c ); }
			else if ( c == '\n' || c == '\r' || c == '\t' ) o.push_back( ' ' );
			else o.push_back( c );
		}
		return o;
	};

	std::string j = "{";
	j += "\"screen\":\"" + esc( screenName ) + "\"";
	j += ",\"campaign\":\"" + esc( getCampaignName().c_str() ) + "\"";

	// Mission name fields -- guard on a valid current mission (campaign-select
	// screen may have none yet).
	const std::string& curMission = getCurrentMission();
	if ( !curMission.empty() ) {
		j += ",\"mission\":\"" + esc( curMission.c_str() ) + "\"";
		j += ",\"missionFriendly\":\"" + esc( getCurrentMissionFriendlyName().c_str() ) + "\"";
		j += ",\"dropWeight\":" + std::to_string( getCurrentDropWeight() );
		j += ",\"maxDropWeight\":" + std::to_string( getMaxDropWeight() );
	}

	j += ",\"cbills\":" + std::to_string( getCBills() );
	j += ",\"resourcePoints\":" + std::to_string( getResourcePoints() );

	// Purchasable mechs -- the bay/purchase population. Empty here = the POAR bug.
	{
		LogisticsVariant* pv[512];
		int pc = 512;
		getPurchasableMechs( pv, pc );
		j += ",\"purchasableCount\":" + std::to_string( pc );
		j += ",\"purchasable\":[";
		int lim = pc < 64 ? pc : 64;
		for ( int i = 0; i < lim; ++i ) {
			if ( i ) j += ",";
			j += "\"" + esc( pv[i] ? pv[i]->getName().c_str() : "" ) + "\"";
		}
		j += "]";
	}

	// Vehicles available to the campaign (POAR early missions sell these).
	{
		const LogisticsVehicle* vv[256];
		int vc = 256;
		getVehicles( vv, vc );
		j += ",\"vehicleCount\":" + std::to_string( vc );
	}

	// Inventory (owned mechs).
	{
		const MechList inv = getInventory();
		j += ",\"inventoryCount\":" + std::to_string( static_cast<int>(std::ssize(inv)) );
		j += ",\"inventory\":[";
		int i = 0;
		for ( auto it = inv.begin(); it != inv.end() && i < 64; ++it, ++i ) {
			if ( i ) j += ",";
			j += "\"" + esc( ( *it )->getName().c_str() ) + "\"";
		}
		j += "]";
	}

	// Force group (the deployed loadout / launch roster).
	{
		const MechList fg = getForceGroup();
		j += ",\"forceGroupCount\":" + std::to_string( static_cast<int>(std::ssize(fg)) );
		j += ",\"forceGroup\":[";
		int i = 0;
		for ( auto it = fg.begin(); it != fg.end() && i < 24; ++it, ++i ) {
			if ( i ) j += ",";
			j += "\"" + esc( ( *it )->getName().c_str() ) + "\"";
		}
		j += "]";
	}

	// Pilots (name + availability).
	{
		LogisticsPilot* pp[256];
		long pcount = 256;
		getPilots( pp, pcount );
		int avail = 0;
		for ( long i = 0; i < pcount; ++i )
			if ( pp[i] && pp[i]->isAvailable() ) ++avail;
		j += ",\"pilotCount\":" + std::to_string( static_cast<int>(pcount) );
		j += ",\"pilotsAvailable\":" + std::to_string( avail );
		j += ",\"pilots\":[";
		long lim = pcount < 48 ? pcount : 48;
		for ( long i = 0; i < lim; ++i ) {
			if ( i ) j += ",";
			j += "{\"name\":\"" + esc( pp[i] ? pp[i]->getName().c_str() : "" )
			   + "\",\"available\":" + ( ( pp[i] && pp[i]->isAvailable() ) ? "true" : "false" ) + "}";
		}
		j += "]";
	}

	// Available missions (campaign-select screen).
	{
		const char* mn[256];
		long mc = 256;
		getCurrentMissions( mn, mc );
		j += ",\"missionListCount\":" + std::to_string( static_cast<int>(mc) );
		j += ",\"missionList\":[";
		long lim = mc < 48 ? mc : 48;
		for ( long i = 0; i < lim; ++i ) {
			if ( i ) j += ",";
			j += "\"" + esc( mn[i] ) + "\"";
		}
		j += "]";
	}

	j += "}";
	mc2_diag::writeEvent( "LOGISTICS", 1, s_dumpSeq, j.c_str() );
}

void LogisticsData::appendAvailability(mc2::czstring pFileName, bool* availableArray )
{
	auto* observation = objectiveObservation();
	auto accepted = [&](mc2::czstring stage, mc2::czstring result, std::string_view payload) {
		if (!observation) { return; }
		for (const auto& technology : observation->technologies) {
			if (technology.path == pFileName) {
				observation->SinkResult("technology", stage, result, payload, technology.dispatch);
			}
		}
	};
	FitIniFile file;
	if ( NO_ERR != file.open( pFileName ) )
	{
		if (observation) { accepted("purchase_file", "rejected", objectiveObservationQuote(pFileName)); }
		if ( false )
		{
			mc2::fmt::print_out("[LOGISTICS] appendAvailability: open FAILED '{}' -- purchase file skipped\n", mc2::fmt::safe(pFileName ? pFileName : "(null)"));
			fflush( stdout );
		}
		return;
	}
	if (observation) { accepted("purchase_file", "opened", objectiveObservationQuote(pFileName)); }
	long result = file.seekBlock( "Components" );
	if ( result == NO_ERR )
	{

		char tmp[32];
		long component;

		bool bAll = 0;
		file.readIdBoolean( "AllComponents", bAll );
		for ( int i = 0; i < 255; i++ )
		{
			{
				mc2::fmt::to_buf(tmp, "Component{:d}", mc2::fmt::as_i32(i));
				if ( NO_ERR != file.readIdLong( tmp, component ) )
					break;

				// Unknown / out-of-range ids (mod or stale purchase data) are skipped, not fatal.
				LogisticsComponent* pComp = (component >= 0 && component < 255) ? getComponent( component ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr) : nullptr;
				if ( !pComp )
				{
					MC2_LOG(Ui, Warn, "[LOGISTICS] appendAvailability: unknown component id {:d} in '{}' -- skipped", mc2::fmt::as_i32(component), mc2::fmt::safe(pFileName ? pFileName : "(null)"));
					continue;
				}
				availableArray[component] = true;

				if ( !pComp->isAvailable() )
					bNewWeapons = true;
				pComp->setAvailable( true );
				if (observation) { accepted("component", "available", std::to_string(component)); }
			}
		}
	}

	char pilotName[255];
	char tmp[256];
	file.seekBlock( "Pilots" );
	for ( int i = 0; i < 255; i++ )
	{
		mc2::fmt::to_buf(tmp, "Pilot{:d}", mc2::fmt::as_i32(i));
		if ( NO_ERR != file.readIdString( tmp, pilotName, 254 ) )
			break;

		const std::string pilotKey = mc2::str::from_c( pilotName );
		for (auto & pilotElem : pilots)
		{
			if ( mc2::str::iequals( pilotElem.getFileName(), pilotKey ) )
			{
				pilotElem.setAvailable( true );
				bNewPilots = true;
				if (observation) { accepted("pilot", "available", objectiveObservationQuote(pilotKey)); }
				
			}

		}
	}

	const auto named = namedVariants( file );
	file.seekBlock( "Mechs" );
	int newAvailableCount = 0;
	char chassisFileName[256];
	for (int i = 0; i < 255; i++ )
	{
		mc2::fmt::to_buf(tmp, "Mech{:d}", mc2::fmt::as_i32(i));
		if ( NO_ERR != file.readIdString( tmp, chassisFileName, 255 ) )
			break;

		for (auto & variant : variants)
		{
			const std::string& mechName = variant->getFileName();
			char realName[1024];
			_splitpath( mechName.c_str(), nullptr, nullptr, realName, nullptr );
			if ( S_stricmp( realName, chassisFileName ) == 0 && named.sells( *variant, variants ) )
			{
				long componentCount = 255;
				long componentArray[256];
				bool bRight = true;
				variant->getComponents( componentCount, componentArray );
				for ( int i = 0; i < componentCount; i++ )
				{
					LogisticsComponent* pComp = getComponent(componentArray[i]).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
					if ( !pComp || !mc2purchase::partSellable( pComp->isAvailable(), pComp->isAmmo() ) ) // unavailable componets
					{
						bRight= false;
						break;
					}
				}

				if ( bRight )
				{
					named.mark( *variant );
					variant->setAvailable( true );
					newAvailableCount++;
					if (observation) { accepted("mech", "available", objectiveObservationQuote(mechName)); }
				}

				if ( !named.has( *variant ) ) break;
			}
		}
	}
}
