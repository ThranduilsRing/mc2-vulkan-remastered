#include "game_rules.h"
#include "../Gates/render_options.h"
// LogisticsVariant: the variant stat getters, component placement checks and lookups, save, and the LogisticsVehicle setup.
// Declared in the class headers; shared names in logisticsvariant_internal.h.
#include "logisticsvariant_internal.h"
#include "logistics_ui_guards.h"
#include <array>
#include "component_rules.h"
#include "classic_grid.h"
#include "mc2fmt.h"
#include "mc2str.h"
#include "objective_text.h"
#include "package_chassis.h"
#include "logistics_component_cap.h"
#include "utils/mc2log.h"
#include "logistics_save_version.h"
#include "purchase_catalog.h"
#include "economy_rules.h"
#include "icon_registry.h"
#include "dobjtype.h"


int LogisticsVariant::getCost( ) const 
{
	int cost = chassis->baseCost;

	for ( int i = 0; i < componentCount; ++i )
	{
		// Built-in electronics were already priced into the chassis before they were editable.
		if (components[i].component->isElectronics() && components[i].xCoord < 0) continue;
		cost += components[i].component->getCost();
	}

	return profileCostAdjustment ? std::max(0, cost + profileCostAdjustment) : cost;
}

int LogisticsVariant::getWeight() const
{
	//Yup.  20% of base weight Plus 7 tons is used by armor and misc components which we do not explicitly track.

	float baseWeight = (chassis->maxWeight * .20) + 7.0;
	// BT2018-FIRST-CLASS P7: a package chassis carries an explicit empty mass (BT structure,
	// engine, armour) so the bay weight and the payload rule in canAddComponent agree.
	if ( chassis->getPackage() )
		baseWeight = chassis->getPackage()->emptyMass;

	for ( int i = 0; i < componentCount; ++i )
	{
		baseWeight += components[i].component->getWeight();
	}

	return baseWeight;
}

const std::string& LogisticsVariant::getMechClass() const
{
	return chassis->mechClass;
}

int			LogisticsVariant::getMaxJumpRange() const
{
	return 5;
}

// BOGUS, this is entirely made up.  There is no real spec for jumpranges yet
int LogisticsVariant::getJumpRange() const
{
	int jumpJetCount = 0;

	for ( int i = 0; i < componentCount; ++i )
	{
		if ( components[i].component->getType() == COMPONENT_FORM_JUMPJET )
			jumpJetCount++;
	}

	if ( jumpJetCount )
		return 5;

	return 0;
}

int LogisticsVariant::getHeat() const
{
	int retVal = 0;
	for ( int i = 0; i < componentCount; ++i )
	{
		retVal += components[i].component->getHeat();
	}

	return retVal;
}

// BOGUS -- range isn't really the right thing to add...
int LogisticsVariant::getArmor( ) const
{
	int retArmor = chassis->baseArmor;

	for ( int i = 0; i < componentCount; ++i )
	{
		if ( components[i].component->getType() == COMPONENT_FORM_BULK )
		{
			// Armor points per BULK unit come from the component's value
			// (compbas Damage column), not a hardcoded 32 — so ferro-fibrous
			// (value 64) gives double the armor of basic Armor Plating (value 32).
			int pts = static_cast<int>(components[i].component->getDamage());
			retArmor += pts > 0 ? pts : 32;
		}
	}

	return retArmor;
}

bool LogisticsVariant::hasXLEngine() const
{
	for ( int i = 0; i < componentCount; ++i )
		if ( components[i].component->getType() == COMPONENT_FORM_ENGINE )
			return true;
	return false;
}

long LogisticsVariant::effectiveSpeed() const
{
	long s = static_cast<long>(chassis->speed);
	if ( hasXLEngine() )
		s = mc2::components::nextSpeedClass( s );
	return s;
}

int LogisticsVariant::getSpeed() const
{
	return effectiveSpeed();
}

std::optional<int> LogisticsVariant::getDisplaySpeed() const
{
	return chassis->getDisplaySpeedForSpeed( effectiveSpeed() );
}
int		LogisticsVariant::getMaxHeat() const
{
	int heat = 0;
	for ( int i = 0; i < componentCount; i++ )
	{
		if ( components[i].component->getType() == COMPONENT_FORM_HEATSINK )
		{
			heat += components[i].component->getDamage();
		}
	}

	return heat + chassis->maxHeat;
}
// MC2_JUMPJETS_ALL (default OFF; launcher Engine Option): allow jump jets on any
// chassis (e.g. mount JJ on a Mad Cat). Centralized here so the mech-bay JJ slot,
// its drop target, and the add-component validation all agree.
bool LogisticsChassis::jumpJetsAllowed() const
{
	const bool s_jumpjetsAll = mc2::rules::campaignToggle("@jumpjets-all", mc2::gate::get<"MC2_JUMPJETS_ALL">());
	return canHaveJumpJets || s_jumpjetsAll;
}

// if you pass in -1's for x and y, we'll figure out where it can go, and return where it went
int LogisticsVariant::canAddComponent( LogisticsComponent* pComponent, long& x, long& y ) const
{
	// Campaign rule PartStore (an original's 'Mech bay): the free weight is the only limit, no heat and no grid; one sensor, one ECM.
	const bool byWeight = LogisticsData::instance && LogisticsData::instance->partsByWeight() && !chassis->getPackage();
	if (byWeight) {
		if (componentCount >= 50) return ADD_COMPONENT_FAILED;
		float mass = chassis->maxWeight * .2f + 7.f + pComponent->getWeight();
		for (int i = 0; i < componentCount; ++i) {
			mass += components[i].component->getWeight();
			if (pComponent->isElectronics() && components[i].component->getType() == pComponent->getType())
				return pComponent->getType() == COMPONENT_FORM_SENSOR ? ONLY_ONE_SENSOR_ALLOWED : ONLY_ONE_ECM_ALLOWED;
		}
		if (mass > chassis->maxWeight + 1e-6f) return COMPONENT_TOO_HEAVY;
		if (pComponent->isElectronics()) { x = -3; y = -3 - pComponent->getID(); return 0; }   // electronics have a place of their own, no cell
	}
	else if (pComponent->isElectronics()) {
		if (componentCount >= 50) return ADD_COMPONENT_FAILED;
		int used = 0, electronics = 0;
		float mass = pComponent->getWeight();
		const auto record = locationRecord();
		for (int i = 0; i < componentCount; ++i) {
			const auto* c = components[i].component;
			mass += c->getWeight();
			if (record.items[i].location == 0)
				used += c->getCriticalSize();
			if (!c->isElectronics()) continue;
			if (c->getType() == pComponent->getType())
				return c->getType() == COMPONENT_FORM_SENSOR ? ONLY_ONE_SENSOR_ALLOWED : ONLY_ONE_ECM_ALLOWED;
			electronics += c->getType() != COMPONENT_FORM_SENSOR;
		}
		const auto& layout = chassis->getLocationLayout();
		const int capacity = layout ? layout->locations[0].slots - layout->fixedInventory[0] : 4;
		if (used + pComponent->getCriticalSize() > capacity ||
			(pComponent->getType() != COMPONENT_FORM_SENSOR && electronics >= 3)) return COMPONENT_SLOT_FULL;
		const double payload = chassis->getPackage() ? chassis->getPackage()->payload : .8 * chassis->maxWeight - 7.0;
		if (mass > payload + 1e-6) return COMPONENT_TOO_HEAVY;
		x = -3; y = -3 - pComponent->getID();
		return packageCheck(pComponent, x, y);
	}
	/*  weight no longer matters
	int weight = getWeight();
	if ( weight + pComponent->getWeight() > chassis->maxWeight )
		return COMPONENT_TOO_HEAVY;*/

	if ( !byWeight && getHeat() + pComponent->getHeat() > getMaxHeat() )
		return COMPONENT_TOO_HOT;
	const int type = pComponent->getType();
	// Hardpoints are an EXPERIMENTAL (location) rule; the CLASSIC backpack grid has none (owner 12-03).
	if (offGridPlacement && !chassis->getPackage() && (type == COMPONENT_FORM_WEAPON || type == COMPONENT_FORM_WEAPON_ENERGY ||
		type == COMPONENT_FORM_WEAPON_BALLISTIC || type == COMPONENT_FORM_WEAPON_MISSILE) &&
		!stockWeaponLocation(pComponent)) return NO_COMPATIBLE_MOUNT;

	if ( pComponent->getType() == COMPONENT_FORM_JUMPJET  )
	{
		// jumpJetsAllowed() honors MC2_JUMPJETS_ALL, so the mech-bay JJ slot
		// (mechlabscreen.cpp:356/1576) and this drop check agree.
		if ( !chassis->jumpJetsAllowed() )
			return JUMPJETS_NOT_ALLOWED;
		else if ( hasJumpJets() )
			return ONLY_ONE_JUMPJET_ALLOWED;
		else if ( ( x!= -1 && x != -2)
					|| ( y != -1 && y != -2 ) )
			return COMPONENT_SLOT_FULL;

		return packageCheck( pComponent, -2, -2 );
	}
	else if ( x == -2 && y == -2 ) // trying to put something illegal in jump jet slot
		return COMPONENT_SLOT_FULL;

	// Only one XL engine upgrade per mech.
	if ( pComponent->getType() == COMPONENT_FORM_ENGINE )
	{
		for ( int i = 0; i < componentCount; ++i )
			if ( components[i].component->getType() == COMPONENT_FORM_ENGINE )
				return ADD_COMPONENT_FAILED;
	}
		 

	// BT2018-FIRST-CLASS P7: a package chassis auto-places into a region with a free mount
	// (the legacy scan below would take the first free cell, even one in the wrong location).
	if ( chassis->getPackage() && x == -1 && y == -1 && !packageAutoPlace( pComponent, x, y ) )
	{
		const int why = packageCheck( pComponent, -1, -1 );
		return why ? why : ADD_COMPONENT_FAILED;
	}

	if ( x!= -1 && y != -1 )
	{
		for ( int i = 0; i < pComponent->getComponentWidth(); i++ )
		{
			for ( int j = 0; j < pComponent->getComponentHeight(); j++ )
			{
				if ( getComponentAtLocation( x + i, y  + j)
					|| x + i >= chassis->componentAreaWidth
					|| ( j + y >= chassis->componentAreaHeight && !( offGridPlacement && y >= chassis->componentAreaHeight ) ) )
					return COMPONENT_SLOT_FULL;
			}  
		}
	}
	else
	{
		for ( int j = 0; j < chassis->componentAreaHeight && x == -1; j++ )
		{
			for ( int i = 0; i < chassis->componentAreaWidth && x == -1; i++ )
			{
				if ( !getComponentAtLocation( i, j ) )
				{
					bool bAdd = true;
					for ( int l = 0; l < pComponent->getComponentHeight(); ++l )
					{
						for ( int k =0; k < pComponent->getComponentWidth(); ++k )
						{

 							if ( getComponentAtLocation( i +k, j + l ) 
								|| ( i + k >= chassis->componentAreaWidth )
								|| ( j +l >= chassis->componentAreaHeight ) )
							{
								bAdd = false;
								break;
								break;
							}
						}
					}

					if ( bAdd )
					{
						x = i;
						y = j;
			
					}
				}

				
			}
		}

		if ( ( x == -1 || y == -1 ) && ( offGridPlacement || byWeight ) )   // the grid is full: below it, as the location rules do
		{
			x = y = -1;
			if ( const auto cell = findOffGridCell( pComponent->getComponentWidth(), pComponent->getComponentHeight() ) )
				std::tie( x, y ) = *cell;
		}
		if ( x == -1 || y == -1 )
		{
			return ADD_COMPONENT_FAILED;
		}
	}

	if ( pComponent->getType() == COMPONENT_FORM_BULK )
	{
		if (omniRulesApply()) return OMNI_ARMOR_FIXED;
		int pts = static_cast<int>(pComponent->getDamage());
		if ( getArmor() + ( pts > 0 ? pts : 32 ) > getMaxArmor() )
			return NO_MORE_ARMOR;
	}

	if ( pComponent->getType() == COMPONENT_FORM_SENSOR )
	{
		if ( !chassis->canHaveAdvSensor )
			return SENSORS_NOT_ALLOWED;
		else if ( hasSensor() )
			return ONLY_ONE_SENSOR_ALLOWED;
	}

	if ( pComponent->getType() == COMPONENT_FORM_ECM  )
	{
		if ( !chassis->canHaveECM )
			return ECM_NOT_ALLOWED;
		else if ( hasECM() )
			return ONLY_ONE_ECM_ALLOWED;
	}

	// BT2018-FIRST-CLASS P7: whole-region placement, a free BT mount, the mass budget.
	if ( chassis->getPackage() )
		return packageCheck( pComponent, x, y );

	

	return 0;

}

std::optional<std::reference_wrapper<const LogisticsChassis::ComponentInfo>> LogisticsVariant::getComponentAtLocation( long x, long y ) const
{
	if ( x == -1 && y == -1 )
		return std::nullopt;
	if (x == -3 && y < -3) {
		for (int i = 0; i < componentCount; ++i)
			if (components[i].component->isElectronics() && components[i].component->getID() == -3 - y)
				return std::cref(components[i]);
		return std::nullopt;
	}

	for ( int i = 0; i < componentCount; ++i )
	{
		LogisticsComponent* pComponent = components[i].component;

		for ( int j = 0; j < pComponent->getComponentHeight(); ++j )
		{
			for ( int k = 0; k < pComponent->getComponentWidth(); ++k )
			{
				if ( components[i].xCoord + k == x
					 && components[i].yCoord + j == y )
				{
					return std::cref(components[i]);
				}
			}
		}
	}

	return std::nullopt;
}

namespace {
template <class Infos>
std::vector<mc2::classic_grid::Rect> gridRects( const Infos& infos )
{
	std::vector<mc2::classic_grid::Rect> out;
	for ( const auto& c : infos )
		if ( c.xCoord >= 0 && c.yCoord >= 0 )   // jump jet / head electronics slots hold no grid cells
			out.push_back( { c.xCoord, c.yCoord, c.component->getComponentWidth(), c.component->getComponentHeight() } );
	return out;
}
}

std::optional<std::pair<long, long>> LogisticsVariant::findOffGridCell( int w, int h ) const
{
	if ( !chassis || chassis->getPackage() )   // a variant torn down on the lab's exit frame has no chassis (owner crash 12-03)
		return std::nullopt;
	return mc2::classic_grid::firstOffGridCell( chassis->componentAreaWidth, chassis->componentAreaHeight, w, h, gridRects( std::span( components, componentCount ) ) );
}

bool LogisticsVariant::hardpointLabOn() const
{
	return mc2::options::current().mechLabLocations || hasOffGridComponents();
}

bool LogisticsVariant::omniRulesApply() const
{
	return mc2::components::omniRulesApply( chassis->omniMech, hardpointLabOn(), mc2::options::current().omniMechRules );
}

bool LogisticsVariant::omniPlacesFree() const
{
	return mc2::components::omniPlacesFree( chassis->omniMech, hardpointLabOn(), mc2::options::current().omniMechRules );
}

bool LogisticsVariant::hasOffGridComponents() const
{
	return chassis && !chassis->getPackage()   // null on the lab's exit frame (owner crash 12-03)
		&& mc2::classic_grid::anyOutside( chassis->componentAreaWidth, chassis->componentAreaHeight, gridRects( std::span( components, componentCount ) ) );
}

const char* LogisticsVariant::mechLabSaveRefusal() const
{
	const bool locationRules = offGridPlacement || chassis->getPackage();
	if (!locationRules)
	{
		const auto cells = gridRects(std::span(components, componentCount));
		for (auto cell = cells.begin(); cell != cells.end(); ++cell)
			if (mc2::classic_grid::outside(chassis->componentAreaWidth, chassis->componentAreaHeight, *cell)
				|| std::any_of(cells.begin(), cell, [&](const auto& other) { return mc2::classic_grid::overlaps(*cell, other); }))
				return "Equipment does not fit in the CLASSIC grid.";
	}
	return mc2pkg::mechLabSaveRefusal(locationRules ? locationRecord() : mc2pkg::LocationVariant{},
		locationRules, getHeat() - getMaxHeat(), getArmor() - getMaxArmor());
}

bool LogisticsVariant::hasJumpJets() const
{
	for ( int i = 0; i < componentCount; i++ )
	{
		if ( components[i].component->getType() == COMPONENT_FORM_JUMPJET )
			return true;
	}

	return false;
}
bool LogisticsVariant::hasECM() const
{
	for ( int i = 0; i < componentCount; i++ )
	{
		if ( components[i].component->getType() == COMPONENT_FORM_ECM )
			return true;
	}

	return false;

}

std::optional<int> LogisticsVariant::getSensorID() const
{
	for (int i = 0; i < componentCount; ++i)
		if (components[i].component->getType() == COMPONENT_FORM_SENSOR) return components[i].component->getID();
	return hasExplicitElectronics() ? std::nullopt : chassis->getSensorID();
}

void LogisticsVariant::materializeElectronics()
{
	// Old saves leave this equipment implicit until the player edits it.
	if (hasExplicitElectronics() || chassis->isVehicle()) return;
	const int version = layoutState.version;
	long x = -3, y = -3;
	if (!hasSensor() && addComponent(chassis->getSensorID().value_or(13), x, y)) {
		components[componentCount - 1].bodyLocation = 0;
		components[componentCount - 1].bodySlot = 2;
	}
	if (!hasECM() && chassis->getECM() && addComponent(*chassis->getECM(), x, y)) {
		components[componentCount - 1].bodyLocation = 0;
		components[componentCount - 1].bodySlot = 3;
	}
	layoutState.version = version;
}

std::optional<int> LogisticsVariant::getECM() const
{
	for (int i = 0; i < componentCount; ++i)
		if (components[i].component->getType() == COMPONENT_FORM_ECM) return components[i].component->getID();
	return hasExplicitElectronics() ? std::nullopt : chassis->getECM();
}
bool LogisticsVariant::hasSensor() const
{
	for ( int i = 0; i < componentCount; i++ )
	{
		if ( components[i].component->getType() == COMPONENT_FORM_SENSOR )
			return true;
	}

	return false;

}


int	LogisticsVariant::getComponentsWithLocation( long& count, long* IDArray, long* xLocationArray, long* yLocationArray )
{
	if ( count < componentCount ) 
		return NEED_BIGGER_ARRAY;

	for ( int i = 0; i < componentCount; ++i )
	{
		IDArray[i] = components[i].component->getID();
		xLocationArray[i] = components[i].xCoord;
		yLocationArray[i] = components[i].yCoord;
	}

	count = componentCount;

	return 0;
}

int	LogisticsVariant::getComponentLocations( long& count, int* locations ) const
{
	const auto record = locationRecord();
	// An unedited stock design keeps its stock (logisticsTable) mounts: -1 selects the legacy sequential
	// mount. Only a lab-edited stock design, or a package chassis (locations authored), mounts by location.
	const bool mountByLocation = record.edited || chassis->getPackage();
	for ( int i = 0; i < componentCount; ++i )
		locations[i] = ( mountByLocation && i < static_cast<int>( record.items.size() ) ) ? record.items[i].location : -1;
	count = componentCount;
	return 0;
}

int	LogisticsVariant::getComponents( long& count, long* array )
{
 	for ( int i = 0; i < componentCount; ++i )
	{
		array[i] = components[i].component->getID();

	}

	count = componentCount;

	return count;

}

std::expected<void, int> LogisticsVariant::removeComponent( long xCoord, long yCoord )
{
	auto found = getComponentAtLocation( xCoord, yCoord );

	if ( !found )
		return std::unexpected(-1);
	const auto* info = &found->get();
	if (omniRulesApply() && info->component && info->component->getType() == COMPONENT_FORM_BULK)
		return std::unexpected(OMNI_ARMOR_FIXED);
	if (info->component->isElectronics()) layoutState.electronicsExplicit = true;

	if ( info->component && info->component->getType() == COMPONENT_FORM_HEATSINK )
	{
		if ( getMaxHeat() - info->component->getDamage() < getHeat() )
			return std::unexpected(INSUFFICIENT_HEAT);
	}

	for ( int i = 0; i < componentCount; i++ )
	{
		if ( &components[i] == info )
		{
			memmove( &components[i], &components[i + 1], (componentCount - ( i + 1 )) * sizeof( LogisticsChassis::ComponentInfo ) );
			break;
		}
	}

	componentCount --;
	if (hasExplicitArmor()) layoutState.armor = armorAllocation();
	// Retain physical placements after editing a version-2 (including classic-view) loadout.
	layoutState.version = std::max(layoutState.version, 1);
	layoutState.edited = true;

	return {};
}

// if you pass in -1's for x and y, we'll figure out where it can go, and return where it went
int		LogisticsVariant::addComponent( LogisticsComponent* pComponent, long& xCoord, long& yCoord )
{
	int retVal = canAddComponent( pComponent, xCoord, yCoord );

	if ( retVal == 0 )
	{
		// Materialise old-save locations before the add promotes the record to v2.
		if (!chassis->getPackage() && layoutState.version < 2 && !restoreLocationRecord(locationRecord()))
			return ADD_COMPONENT_FAILED;
		const auto location = chassis->getPackage() ? std::optional<int>{} : stockWeaponLocation(pComponent);
		if ( addComponent( pComponent->getID(), xCoord, yCoord ) )
		{
			if (location) {
				auto& added = components[componentCount - 1];
				added.bodyLocation = *location; added.bodySlot = 0; added.layoutHardpoint = 0;
				while (std::any_of(components, components + componentCount - 1, [&](const auto& item) { return item.bodyLocation == *location && item.bodySlot == added.bodySlot; })) ++added.bodySlot;
				layoutState.version = 2; layoutState.edited = true;
			}
			if (pComponent->isElectronics()) layoutState.electronicsExplicit = true;
			return 0;
		}
		else
			return ADD_COMPONENT_FAILED;
	}

	return retVal;
}

bool	LogisticsVariant::putBack( LogisticsComponent* pComponent, long& xCoord, long& yCoord, int location )
{
	if ( !pComponent || (!chassis->getPackage() && layoutState.version < 2 && !restoreLocationRecord(locationRecord())) )
		return false;
	if ( !addComponent( pComponent->getID(), xCoord, yCoord ) )
		return false;
	auto& added = components[componentCount - 1];
	// Without a body location (grid view) the part takes the mount addComponent would choose, never the legacy round-robin left leg.
	const auto mount = location >= 0 ? std::optional<int>{location} : chassis->getPackage() ? std::optional<int>{} : stockWeaponLocation(pComponent);
	if ( mount ) {
		const int where = *mount;
		added.bodyLocation = where; added.bodySlot = 0; added.layoutHardpoint = 0;
		while (std::any_of(components, components + componentCount - 1, [&](const auto& item) { return item.bodyLocation == where && item.bodySlot == added.bodySlot; })) ++added.bodySlot;
		layoutState.version = 2; layoutState.edited = true;
	}
	if ( pComponent->isElectronics() ) layoutState.electronicsExplicit = true;
	return true;
}

long LogisticsVariant::save( FitIniFile& file, long counter )
{
	const auto record = locationRecord();
	char tmp[256];
	mc2::fmt::to_buf(tmp, "Variant{:d}", mc2::fmt::as_i32(counter));
	file.writeBlock( tmp );
	
	// A layout-revised package chassis names itself under LayoutChassis, so an older reader (which asks for Chassis) rejects the
	// block instead of restoring its coordinates on a layout it does not know (code/logistics_save_version.h).
	const int layoutRev = chassis->getPackage() ? chassis->getPackage()->layoutRev : 1;
	file.writeIdString( mc2::logistics_save::variantChassisKey( layoutRev ), chassis->fileName.c_str() );
	if ( mc2::logistics_save::layoutRevised( layoutRev ) )
		file.writeIdLong( "LayoutRev", layoutRev );
	file.writeIdString("PurchasePack", mc2purchase::chassisSource(chassis->fileName).c_str());
	file.writeIdString( "VariantName", variantName.c_str() );
	return mc2pkg::writeLocationVariant(file, record) ? 0 : -1;
}

void LogisticsVariant::setName( std::string name )
{
	variantName = std::move( name );
}

int	LogisticsVariant::getComponents( long& count, LogisticsComponent** array )
{
	if ( count < componentCount ) 
		return NEED_BIGGER_ARRAY;

	for ( int i = 0; i < componentCount; ++i )
	{
		array[i] = components[i].component;
	}

	count = componentCount;

	return 0;

}

std::optional<std::reference_wrapper<LogisticsComponent>> LogisticsVariant::getCompAtLocation( int i, int j, long& realI, long& realJ )
{
	realI = realJ = -1;
	auto pInfo = getComponentAtLocation( i, j );

	if ( pInfo )
	{
		realI = pInfo->get().xCoord;
		realJ = pInfo->get().yCoord;
		if ( pInfo->get().component )
			return *pInfo->get().component;
	}

	return std::nullopt;
}

int	LogisticsVariant::getComponentLocation( LogisticsComponent* pComp, long& x, long& y )
{
	auto pInfo = getComponentAtLocation( x, y );
	x = y = -1;

	if ( pInfo )
	{
		x = pInfo->get().xCoord;
		y = pInfo->get().yCoord;
	}
	else
	{
		for ( int i = 0; i < componentCount; i++ )
		{
			if ( (components[i].component) == pComp )
			{
				x = components[i].xCoord;
				y = components[i].yCoord;
				return 0;
			}
		}
		return COMPONENT_NOT_FOUND;
	}
	
	return 0;

}

int			LogisticsVariant::getOptimalRangeString(std::uint32_t& color) const
{
	float rangeDamage[3];
	memset( rangeDamage, 0, sizeof ( float ) * 3 );

	color = mc2::logistics_ui::kRangeColors[0];		// written even when no weapon contributes (callers pass an uninitialised colour)
	float maxDamage = -1.f;

	for ( int i = 0; i < componentCount; i++ )
	{
		if ( components[i].component->isWeapon() )
		{
			float damageTimeRating = components[i].component->getDamage();
			if ( components[i].component->getRecycleTime() )
				damageTimeRating = components[i].component->getDamage() / components[i].component->getRecycleTime();	
			rangeDamage[components[i].component->getRangeType()] += damageTimeRating;

			if ( rangeDamage[components[i].component->getRangeType()] > maxDamage )
				maxDamage = rangeDamage[components[i].component->getRangeType()];
	
		}
	}

	for (int i = 0; i < 3; i++ )
	{
		if ( rangeDamage[i] == maxDamage )
		{
			color = mc2::logistics_ui::kRangeColors[i];
			return IDS_HOTKEY1 + i;
		}
	}

	return IDS_HOTKEY1;

	
}

bool		LogisticsVariant::allComponentsAvailable( bool weaponsCovered ) const
{

	// 06/05/01 hack, we wan't to hide this atlas for the whole game.
	if ( mc2::str::iequals( variantName, "Renard's Atlas" ) )
		return 0;

	for ( int i = 0; i < componentCount; i++ )
	{
		if ( !components[i].component->isAvailable() && !( weaponsCovered && components[i].component->isWeapon() ) )
			return false;
	}

	return true;

}

void		LogisticsVariant::setAvailable( bool available ) 
{ 
	// 06/05/01 hack, we wan't to hide this atlas for the whole game.
	if ( mc2::str::iequals( variantName, "Renard's Atlas" ) )
		availableToUser = 0;

	else
		availableToUser = available; 
}

LogisticsVariant::LogisticsVariant(const LogisticsVehicle& vehicle, int chassisId)
	: LogisticsVariant(std::make_unique<LogisticsChassis>(vehicle).release(), true)
{
	chassis->ID = chassisId;
	ID = chassisId;
	variantName = chassis->getDisplayName();
	componentCount = vehicle.componentCount;
	std::copy_n(vehicle.components, componentCount, components);
	for (long i = 0; i < componentCount; ++i) components[i].location = CHEST;
}

bool LogisticsChassis::readFoot( FitIniFile& file, float tons, bool vehicle )
{
	// The marks GroundVehicle reads from the object's General block, with its defaults (both TRUE when absent).
	bool sensorContact = true, pathLocks = true;
	if ( vehicle && tons <= 5.f && file.seekBlock( "General" ) == NO_ERR )
	{
		if ( file.readIdBoolean( "IsSensorContact", sensorContact ) != NO_ERR ) sensorContact = true;
		if ( file.readIdBoolean( "PathLocks", pathLocks ) != NO_ERR ) pathLocks = true;
	}
	return mc2::rules::footInfantry( tons, vehicle, sensorContact, pathLocks );
}

void LogisticsChassis::setTableCell( long icon )
{
	if ( csvIconIndex < 0 )
		csvIconIndex = iconPictureIndex;	// the cell the mission's BattleMech reads, before the table replaces it
	iconPictureIndex = icon;
	if ( icon > 0 )
		iconSheet = "data/art/mc2x_mechicons.tga";
}

void LogisticsChassis::readVehicleCell( FitIniFile& file )
{
	// What the mission reads: a ground vehicle's picture is its fit's General IconIndex (GroundVehicle::init, 0 when absent). A mech-type
	// object (every helicopter) has none: its BattleMech reads the chassis CSV's cell and the mission draws it as a mech (MechIcon, the mech
	// strip and a mech's named art), so it takes the chassis CSV's cell back from a campaign table's and draws from the mech sheet.
	long type = -1;
	bMechObject = file.seekBlock( "ObjectClass" ) == NO_ERR && file.readIdLong( "ObjectTypeNum", type ) == NO_ERR && type == BATTLEMECH_TYPE;
	if ( bMechObject )
	{
		if ( csvIconIndex >= 0 )
		{
			iconPictureIndex = csvIconIndex;
			iconSheet.clear();
		}
		return;
	}
	long index = 0;
	if ( file.seekBlock( "General" ) != NO_ERR || file.readIdLong( "IconIndex", index ) != NO_ERR )
		index = 0;
	iconPictureIndex = index;
	iconSheet = std::string( unit_icons::kVehicleStrip );
}

void LogisticsVehicle::init( FitIniFile& file )
{
	bIsVehicle = true;   // VEHICLE-AUTO-PILOT-1: this chassis is a vehicle/support unit
	componentCount = 0;
	
	file.seekBlock( "ObjectType" );
	// A vehicle file without an AppearanceName has an empty chassis file name; the old read left an uninitialised buffer in it.
	fileName = objective_text::readPlain( file, "AppearanceName" ).value_or( std::string() );
	appearanceName = fileName;   // LogisticsData::addVehicle replaces fileName with the catalog's path; the mission still names the unit by this

	file.seekBlock( "General" );
	file.readIdLong( "DescIndex", chassisNameID );
	file.readIdFloat( "CurTonnage", maxWeight );
	float rating = 25;
	file.readIdFloat("BattleRating", rating);
	baseCost = static_cast<long>(rating * 100);
	if (baseCost <= 0) {
		FitIniFile prices;
		if (prices.open("data/defs/purchase/vehicle_prices.fit") == NO_ERR && prices.seekBlock("VehiclePrices") == NO_ERR) {
			long perTon = 0, minimum = 0;
			prices.readIdLong("PerTon", perTon);
			prices.readIdLong("Minimum", minimum);
			long roleRate = 0;
			if (prices.readIdLong(fileName.c_str(), roleRate) == NO_ERR) perTon = roleRate;
			baseCost = mc2purchase::vehiclePrice(baseCost, maxWeight, perTon, minimum);
		}
	}
	maxHeat = 0;
	helpID = encyclopediaID = IDS_VEHICLE_DESCRIPTION_0;
	componentAreaWidth = 6;
	componentAreaHeight = 9;
	// IconIndex counts cells of the vehicle HUD strip, the sheet the salvage row and the force group draw from; 0 is a cell (a tank).
	iconPictureIndex = 0;
	file.readIdLong( "IconIndex", iconPictureIndex );
	iconSheet = std::string( unit_icons::kVehicleStrip );
	bFoot = readFoot( file, maxWeight, true );
	iconFileNames[0] = "MCL_GN_MECHICONRAVEN";
	iconFileNames[1] = iconFileNames[2] = "MCL_MC_MECHPAYLOADRAVEN";

	mechClass = cLoadString(IDS_VEHICLE_CLASS, 256).c_str();

	if ( NO_ERR !=file.readIdLong( "HouseID", houseID ) )
	{
		houseID = -1;
	}
	if ( NO_ERR != file.readIdLong( "EncyclopediaID", encyclopediaID ) )
	{
		encyclopediaID = IDS_VEHICLE_DESCRIPTION_0;
	}

	file.seekBlock( "VehicleDynamics" );
	file.readIdFloat( "MaxVelocity", speed );

	const char* parts[5] = { "Front", "Left", "Right", "Rear", "Turret" };

	baseArmor = 0;

	unsigned char pts = 0;
	for (auto & part : parts)
	{
		if ( NO_ERR != file.seekBlock( part ) )
			continue;
		file.readIdUChar( "MaxArmorPoints", pts );
		baseArmor += pts;
		file.readIdUChar( "CurInternalStructure", pts );
		baseArmor += pts;

	}

	maxArmor = baseArmor;
	file.seekBlock( "InventoryInfo" );
	file.readIdUChar( "NumWeapons", pts );

	char blockName[256];
	bool truncated = false;
	componentCount = mc2::logistics_cap::appendInventoryItems( static_cast<int>( componentCount ), 4, pts, [&]( int i, int slot )
	{
		mc2::fmt::to_buf(blockName, "Item:{:d}", mc2::fmt::as_i32(i));
		if ( NO_ERR != file.seekBlock( blockName ) )
			return false;
		unsigned char fitID;
		file.readIdUChar( "MasterID", fitID );
		LogisticsComponent* pComponent = LogisticsData::instance->getComponent( fitID ).transform([](auto ref) { return &ref.get(); }).value_or(nullptr);
		if ( !pComponent )
			return false;
		components[slot].component = pComponent;
		components[slot].xCoord = 0;
		components[slot].yCoord = 0;
		return true;
	}, truncated );
	if ( truncated )
		MC2_LOG(Core, Warn, "logistics: vehicle FIT lists more than {} components, extras ignored", mc2::logistics_cap::kMaxComponents);
}

int LogisticsVehicle::getComponents( long& count, LogisticsComponent** array )
{
	gosASSERT( componentCount <= count );
	
	for ( int i = 0; i < componentCount; ++i )
	{
		array[i] = components[i].component;

	}

	count = componentCount;

	return count;
}

// Ground vehicles whose chassis CSV lists no weapons (the MC2X campaign CSVs) are armed by the weapon
// list in their object fit: take that list so the purchase screen shows the loadout the unit fights with.
bool LogisticsVariant::addFitWeapons( FitIniFile& file )
{
	if ( NO_ERR != file.seekBlock( "VehicleDynamics" ) )
		return false;
	for ( long i = 0; i < componentCount; ++i )
		if ( components[i].component && components[i].component->isWeapon() )
			return false;
	if ( NO_ERR != file.seekBlock( "InventoryInfo" ) )
		return false;
	unsigned char numWeapons = 0;
	file.readIdUChar( "NumWeapons", numWeapons );
	bool added = false;
	char blockName[64];
	for ( int i = 4; i < 4 + numWeapons && componentCount < mc2::logistics_cap::kMaxComponents; i++ )
	{
		mc2::fmt::to_buf( blockName, "Item:{:d}", mc2::fmt::as_i32( i ) );
		unsigned char fitID = 0;
		if ( NO_ERR != file.seekBlock( blockName ) || NO_ERR != file.readIdUChar( "MasterID", fitID ) )
			continue;
		LogisticsComponent* pComponent = LogisticsData::instance->getComponent( fitID ).transform( []( auto ref ) { return &ref.get(); } ).value_or( nullptr );
		if ( !pComponent )
			continue;
		components[componentCount] = {};
		components[componentCount].component = pComponent;
		components[componentCount].location = CHEST;
		componentCount++;
		added = true;
	}
	return added;
}
