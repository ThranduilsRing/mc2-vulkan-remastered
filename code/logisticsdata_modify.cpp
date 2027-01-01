// LogisticsData: current-mission accessors, mech modification accept / cancel, and the encrypt / decrypt helpers.
// Declared in the class headers; shared names in logisticsdata_internal.h.
#include "logisticsdata_internal.h"
#include <algorithm>
#include "dropweight_rules.h"
#include "mechlab_rows.h"
#include "logistics_var_codec.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "logistics_var_encode.h"
#include "utils/mc2log.h"
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include "Platform/NativeFile.hpp"
#include "Platform/Process.hpp"

namespace {
std::map<long, long> weaponCounts(LogisticsVariant* variant) {
	std::map<long, long> result;
	if (!variant) return result;
	long count = variant->getComponentCount();
	std::vector<LogisticsComponent*> components(count);
	variant->getComponents(count, components.data());
	for (long i = 0; i < count; ++i)
		if (components[i] && components[i]->isWeapon()) ++result[components[i]->getID()];
	return result;
}
}

bool LogisticsData::canAddWeapon(LogisticsComponent* component) {
	const long cap = mc2::rules::weaponSupplyCap(rules().weaponSupply);
	if (!cap || !component || !component->isWeapon()) return true;
	auto delta = weaponCounts(modifiedVariant.get());
	++delta[component->getID()];
	for (const auto& [id, count] : weaponCounts(oldVariant)) delta[id] -= count;
	if (!component->isAvailable() && delta[component->getID()] > missionInfo->weaponSupply.spare[component->getID()]) return false;
	return missionInfo->weaponSupply.allows(cap, delta);
}

bool LogisticsData::hasRecoveredWeapon(LogisticsComponent* component) {
	if (!rules().weaponSupply || !component || !component->isWeapon()) return false;
	const auto id = component->getID();
	const auto& spare = missionInfo->weaponSupply.spare;
	return (spare.contains(id) && spare.at(id) > 0) || weaponCounts(oldVariant)[id] > 0;
}

bool LogisticsData::settleWeaponSupply(LogisticsVariant* target, bool commit) {
	const long cap = mc2::rules::weaponSupplyCap(rules().weaponSupply);
	if (!cap) return true;
	auto delta = weaponCounts(target);
	for (const auto& [id, count] : weaponCounts(oldVariant)) delta[id] -= count;
	for (const auto& [id, count] : delta) {
		auto component = getComponent(static_cast<int>(id));
		const auto& spare = missionInfo->weaponSupply.spare;
		if (component && !component->get().isAvailable() && count > (spare.contains(id) ? spare.at(id) : 0)) return false;
	}
	if (!missionInfo->weaponSupply.allows(cap, delta)) return false;
	if (commit) missionInfo->weaponSupply.settle(delta);
	return true;
}


const std::string& LogisticsData::getCurrentMission() const
{
	return missionInfo->getCurrentMission(); 
}

const std::string& LogisticsData::getLastMission() const
{
	return missionInfo->getLastMission(); 
}

std::string LogisticsData::getCurrentABLScript() const
{
	// missionInfo may be null before bg init thread completes -- return empty so
	// the caller's `if (!brainfile.empty())` guard skips tutorial brain load safely.
	return missionInfo ? missionInfo->getCurrentABLScriptName() : std::string();
}

std::optional<long> LogisticsData::getCurrentMissionTune()
{
	return missionInfo->getCurrentLogisticsTuneId();
}

long LogisticsData::getCurrentMissionId()
{
	return missionInfo->getCurrentMissionId();
}

void LogisticsData::stockVehicle( LogisticsVariant* pVar )
{
	if ( pVar ) vehicleStock.add( pVar->getName() );
}

void LogisticsData::clearInventory()
{
	if ( currentlyModifiedMech )
		cancelMechModfications();
	for ( auto iter = inventory.begin(); iter != inventory.end(); ++iter )
	{
		(*iter)->setPilot( nullptr );
	}

	inventory.clear();
}

int	LogisticsData::getPilotCount()
{
	return static_cast<int>(std::ssize(pilots));
}
int	LogisticsData::getPilots( LogisticsPilot** pArray, long& count )
{
	ensureMechBayDataLoaded("getPilots");
	if ( count < std::ssize(pilots) )
	 {
		return NEED_BIGGER_ARRAY;
	 }	 

	 count= 0;

	 for (auto & pilot : instance->pilots)
	 {
		 pArray[count++] = &pilot;
	 }

	 return 0;
}

int LogisticsData::getMaxDropWeight() const
{
	return  missionInfo->getCurrentDropWeight() + rules().dropWeightStep * missionInfo->getDropWeightPurchases();
}

bool LogisticsData::isOverDropLimit() const
{
	return dropweight::overLimit( getCurrentDropWeight(), getMaxDropWeight() );
}

int LogisticsData::getDropWeightPurchases() const
{
	return missionInfo->getDropWeightPurchases();
}

long LogisticsData::getDropWeightPrice() const
{
	return dropweight::priceForNext( missionInfo->getDropWeightPurchases() );
}

bool LogisticsData::buyDropWeight()
{
	const long price = getDropWeightPrice();
	if ( !dropweight::purchaseAvailable( MPlayer != nullptr ) || missionInfo->getCBills() < price )
		return false;
	missionInfo->decrementCBills( static_cast<int>( price ) );
	missionInfo->addDropWeightPurchase( price );
	return true;
}

bool LogisticsData::canRefundDropWeight() const
{
	return dropweight::canRefundStep( missionInfo->getDropWeightPurchases(), getCurrentDropWeight(), getMaxDropWeight(), rules().dropWeightStep );
}

long LogisticsData::refundDropWeight()
{
	if ( !canRefundDropWeight() )
		return 0;
	const long back = missionInfo->refundDropWeightStep();
	missionInfo->incrementCBills( static_cast<int>( back ) );
	return back;
}

int LogisticsData::getCurrentDropWeight() const
{
	long retVal = 0;
	for (auto & iter : instance->inventory)
	{
		if ( iter->getForceGroup() )
		{
			retVal += iter->getMaxWeight();
		}

	}

	return retVal;

}

int LogisticsData::getPlaces() const { return missionInfo ? missionInfo->getPlaces() : 12; }

bool	LogisticsData::canAddMechToForceGroup( LogisticsMech* pMech )
{
	if ( !pMech )
		return 0;

	int maxUnits = getPlaces();

#ifndef VIEWER
	if ( MPlayer )
	{
		long playerCount = 0;
		MPlayer->getPlayers( playerCount );
		if ( playerCount > 0 )
			maxUnits = MAX_MULTIPLAYER_MECHS_IN_LOGISTICS/playerCount;

		maxUnits = std::min(maxUnits, 12);
	}
#endif

	int fgCount = 0;
	
	for (auto & iter : instance->inventory)
	{
		if ( iter->getForceGroup() )
			{
				fgCount ++;
			}


	}

	if ( fgCount >= maxUnits )
		return 0;


	return (pMech->getMaxWeight() + getCurrentDropWeight() <= getMaxDropWeight() ) ? 1 : 0;
}


int LogisticsData::getVariantsInInventory( LogisticsVariant* pVar, bool bIncludeForceGroup )
{
	long retVal = 0;
	for (auto & iter : instance->inventory)
	{
		if ( iter->getVariant() == pVar )
		{
			if ( !iter->getForceGroup() || bIncludeForceGroup )
			{
				retVal ++;
			}
		}

	}

	return retVal;

}

int		LogisticsData::getChassisVariants( const LogisticsChassis* pChassis, 
										  LogisticsVariant** pVar, 
										  int& maxCount )
{
	int retVal = 0;
	
	int i = 0;
	for (auto & variant : variants)
		{
			if ( variant->getChassis() == pChassis  )
			{
				if ( i < maxCount )
					pVar[i]	= variant.get();
				else 
					retVal = NEED_BIGGER_ARRAY;
				++i;

				
			} 
		}

	maxCount = i;

	return retVal; 
}


std::expected<void, int> LogisticsData::setMechToModify( LogisticsMech* pMech )
{
	if ( !pMech )
		return std::unexpected(-1);
	const auto step = mc2::mechlab_rows::editStep( currentlyModifiedMech, pMech );
	if ( step == mc2::mechlab_rows::EditStep::KeepEdit )
		return {};
	if ( step == mc2::mechlab_rows::EditStep::EndOpenEditThenSwitch )
	{
		if ( auto result = cancelMechModfications(); !result )
			return result;
	}
	ensureMechBayDataLoaded("setMechToModify");
	currentlyModifiedMech = pMech;
	oldVariant = pMech->getVariant();

	modifiedVariant = std::make_unique<LogisticsVariant>( *oldVariant );
	pMech->setVariant( modifiedVariant.get() );

	return {};
}

namespace {
int currentProcessId()
{
	return mc2::platform::ProcessId();
}
}

bool decryptFile (mc2::czstring inputFile, mc2::czstring outputFile)
{
	PAUSE(("%s", ""));

	//Now we decrypt this by lz deCompressing the zlib file created.
	// Then zlib deCompressing the resulting zlib data into the raw File again.
	// Since our LZ compression is pretty much non-standard, that should be enough.
	// Malformed input (bad lengths, truncated payload, decode mismatch) returns false: no STOP, no output written.
	File dataFile;
	if (dataFile.open(inputFile) != NO_ERR)
		return false;
	auto raw = mc2::logistics_save::decodeVarImage(dataFile);
	dataFile.close();
	if (!raw)
	{
		MC2_LOG(Io, Error, "logistics: variant file {} is malformed (code 0x{:x}); skipped", inputFile, static_cast<unsigned long>(raw.error()));
		return false;
	}

	File binFile;
	if (binFile.create(outputFile) != NO_ERR)
		return false;
	const long want = static_cast<long>(raw->size());
	const bool wrote = binFile.write(raw->data(), raw->size()) == want;
	binFile.close();
	return wrote;
}

const char* LogisticsData::mechLabSaveRefusal() const
{
	if (!currentlyModifiedMech || !modifiedVariant)
		return "There is no open variant to save.";
	// Stock designs predate the equipment limits applied to edits.
	const bool stockDesign = !modifiedVariant->getChassis()->getPackage()
		&& std::any_of(variants.begin(), variants.end(), [this](const auto& variant) {
			return variant->isDesignerMech() && modifiedVariant->matchesStockLoadout(*variant);
		});
	return stockDesign ? nullptr : modifiedVariant->mechLabSaveRefusal();
}

std::expected<void, const char*> LogisticsData::acceptMechModifications( mc2::czstring name )
{
	if (const auto* reason = mechLabSaveRefusal()) return std::unexpected(reason);
	for ( auto& variant : variants )
		if ( variant->isDesignerMech() && mc2::str::iequals( variant->getName(), mc2::str::from_c( name ) ) )
			return std::unexpected("A stock design cannot be replaced. Choose another name.");
	if (!settleWeaponSupply(modifiedVariant.get(), true))
		return std::unexpected("Weapon supply exhausted. Strip weapons from recovered mechs or wait until the next mission.");

	bool bFound = 0;
	if ( oldVariant )
	{
		missionInfo->incrementCBills( oldVariant->getCost() );
	}
	if ( oldVariant && oldVariant->isDesignerMech() )
	{
		bFound = 1;
	}
	else
	{
		for (auto & iter : inventory)
		{
			if ( iter->getVariant() == oldVariant && iter.get() != currentlyModifiedMech  )
			{
				bFound = 1;
			}
		}
	}

	if ( !bFound )
	{
		const auto vIter = std::find_if( variants.begin(), variants.end(),
			[this](const auto& variant) { return variant.get() == oldVariant; } );
		if ( vIter != variants.end()
			&& mc2::str::iequals( oldVariant->getName(), mc2::str::from_c( name ) ) )
		{
			variants.erase( vIter );
		}
	}

	// Every variant that already carries the new name is deleted, in list order, before the modified variant takes the name.
	const std::string wanted = mc2::str::from_c( name );
	for ( auto vIter = variants.begin(); vIter != variants.end(); )
	{
		if ( mc2::str::iequals( (*vIter)->getName(), wanted ) )
		{
			vIter = variants.erase( vIter );
		}
		else
			++vIter;
	}

	currentlyModifiedMech->getVariant()->setName( wanted );
	variants.push_back( std::move(modifiedVariant) );
	missionInfo->decrementCBills( currentlyModifiedMech->getVariant()->getCost() );

	currentlyModifiedMech = nullptr;
	oldVariant = nullptr;


	// temporary, looking for dangling pointers
	for (auto & iter : inventory)
	{
		if ( iter->getVariant()->getCost() )
		{
			bFound = 1;
		}
	}
 
#ifndef VIEWER

	if ( MPlayer )
	{
		// save the player created variants
		for (auto & variant : variants)
		{
			if ( !variant->isDesignerMech() )
			{
				FullPathFileName mechFile;
				mechFile.init("data" PATH_SEPARATOR "multiplayer" PATH_SEPARATOR ,variant->getName().c_str(),".var");

				// Plaintext FIT goes to a per-process scratch (never ending in .var: startMultiPlayer enumerates .var), is read back whole,
				// then replaces the old .var through the staged writer. Any failure keeps the previous .var.
				const std::filesystem::path finalPath = static_cast<const char*>(mechFile);
				const std::filesystem::path scratchPath = finalPath.string() + ".plain." + std::to_string(currentProcessId()) + ".tmp";
				const char* failedStep = nullptr;
				{
					FitIniFile file;
					const std::string scratchName = scratchPath.string();
					if (file.create(scratchName.c_str()) != NO_ERR)
						failedStep = "scratch_create";
					else
					{
						variant->save( file, 0 );
						file.close();
						if (file.writeFailed())
							failedStep = "scratch_write";
					}
				}
				if (!failedStep)
				{
					std::error_code ec;
					const auto expectedBytes = std::filesystem::file_size(scratchPath, ec);
					std::vector<unsigned char> bytes(ec ? 0 : static_cast<size_t>(expectedBytes));
					const std::string scratchStr = scratchPath.string();
					const int fd = bytes.empty() ? -1 : mc2::platform::OpenLooseRead(scratchStr.c_str(), true);
					const std::int64_t got = fd < 0 ? -1 : mc2::platform::ReadLooseDescriptor(fd, bytes.data(), bytes.size());
					if (fd >= 0)
						mc2::platform::CloseLooseFile(fd);
					if (ec || got != static_cast<std::int64_t>(bytes.size()))
						failedStep = "scratch_readback";
					else
						failedStep = mc2::logistics_save::writeVarFileStaged(finalPath, bytes);
				}
				{
					std::error_code ignored;
					std::filesystem::remove(scratchPath, ignored);
				}
				if (failedStep)
					MC2_LOG(Io, Error, "var save: variant {} not saved at step {}; previous .var kept", variant->getName(), failedStep);
			}
		}
	}

#endif

	return {};
}
std::expected<void, const char*> LogisticsData::acceptMechModificationsUseOldVariant( mc2::czstring name )
{
	if (const auto* reason = mechLabSaveRefusal()) return std::unexpected(reason);
	auto target = getVariant(name);
	if (!target) return std::unexpected("The selected variant is no longer available.");
	if (!settleWeaponSupply(&target->get(), true))
		return std::unexpected("Weapon supply exhausted. Strip weapons from recovered mechs or wait until the next mission.");

	if ( oldVariant )
	{
		missionInfo->incrementCBills( oldVariant->getCost() );
	}

	LogisticsVariant* pVar = getVariant( name ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);

	if ( !pVar )
		Assert( 0, 0, "couldn't find the old variant\n" );

	modifiedVariant.reset();

	currentlyModifiedMech->setVariant( pVar );
	missionInfo->decrementCBills( pVar->getCost() );
	
	currentlyModifiedMech = nullptr;
	oldVariant = nullptr;	

	return {};
}

bool LogisticsData::canReplaceVariant( mc2::czstring name )
{
	int nameCount = 0;
	const std::string wanted = mc2::str::from_c( name );
	for (auto & iter : inventory)
		{
			if ( mc2::str::iequals( iter->getName(), wanted ) )
			{
				nameCount++;
				if ( iter->getVariant() != oldVariant && iter.get() != currentlyModifiedMech )
				{
					return 0;
				}
			}
		}

		if ( nameCount > 1 )
			return 0;

		for (auto & variant : variants)
		{
			if ( variant->isDesignerMech() && mc2::str::iequals( variant->getName(), wanted ) )
				return 0;
		}

		return true;
}

bool	LogisticsData::canDeleteVariant( mc2::czstring name )
{
	auto pVariant = getVariant( name );
	if ( !pVariant )
		return 0;
		
	if ( !canReplaceVariant(name) )
		return 0;

	const std::string wanted = mc2::str::from_c( name );
	if ( (currentlyModifiedMech && mc2::str::iequals( currentlyModifiedMech->getName(), wanted )) ||
		 (oldVariant && mc2::str::iequals( oldVariant->getName(), wanted )) )
		return 0;

	return 1;

}

std::expected<void, int> LogisticsData::cancelMechModfications()
{
	if ( !currentlyModifiedMech )
		return std::unexpected(-1);

	modifiedVariant.reset();

	currentlyModifiedMech->setVariant( oldVariant );

	oldVariant = nullptr;
	currentlyModifiedMech = nullptr;

	return {};
}

std::string			LogisticsData::getCurrentOperationFileName()
{
	return missionInfo->getCurrentOperationFile();
}
std::string			LogisticsData::getCurrentVideoFileName()
{
	return missionInfo->getCurrentVideo();
}

std::string			LogisticsData::getCurrentMissionDescription()
{
	return missionInfo->getCurrentMissionDescription();
}


std::string				LogisticsData::getCurrentMissionFriendlyName( )
{
	return missionInfo->getCurrentMissionFriendlyName();
}

std::string				LogisticsData::getMissionFriendlyName( mc2::czstring missionName )
{
	return missionInfo->getMissionFriendlyName( missionName );
}

std::string				LogisticsData::getMissionPurchaseFile( mc2::czstring missionName ) const
{
	return missionInfo ? missionInfo->getMissionPurchaseFile( missionName ) : std::string();
}
