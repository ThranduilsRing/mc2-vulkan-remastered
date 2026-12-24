#ifndef LOGISTICSMECH_H
#define LOGISTICSMECH_H
//===========================================================================//
//LogisticsMech.h			: Interface for the LogisticsMech component.     //
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

class LogisticsPilot;

#include"logisticsvariant.h"
#include "campaign_extra.h"

class LogisticsMech
{
	public:

		LogisticsMech( LogisticsVariant*, int count );
		~LogisticsMech();

		inline int getID(){ return ID; }
		inline int getInstanceID() { return ID >> 24; }
		void	setPilot( LogisticsPilot* pPilot );
		inline LogisticsPilot* getPilot( ) { return pilot; }
		// A unit the campaign hides (foot infantry it does not sell) takes no pilot but stays in the file as it was saved: its pilot key is kept and written back.
		void	keepPilotKey( std::string key ) { keptPilotKey = std::move( key ); }
		const std::string& getKeptPilotKey() const { return keptPilotKey; }
		inline int getForceGroup() { return forceGroup; }
		inline void setForceGroup( int bInForceGroup ) { forceGroup = bInForceGroup; }
		const std::string&	getFileName() const { return pVariant->chassis->fileName; }
		inline bool		isAvailable() const { return pVariant->availableToUser; }
		unsigned long	getID() const { return pVariant->ID; }
		float			getMaxWeight() const { return pVariant->chassis->maxWeight; }
		long			getChassisName() const { return pVariant->chassis->chassisNameID; }
		std::string		getChassisDisplayName() const { return pVariant->getChassisDisplayName(); }
		const std::string&	getName() const { return pVariant->variantName; }
		long			getEncyclopediaID() const { return pVariant->chassis->encyclopediaID; }
		long			getHelpID() const { return pVariant->chassis->helpID; }
		long			getBaseCost() const { return pVariant->chassis->baseCost; }
		long			getComponentCount() const { return pVariant->componentCount; }
		int				canAddComponent( LogisticsComponent* pComponent, long x, long y ) const
		{ return pVariant->canAddComponent( pComponent, x, y ); }
		int				getCost() const { return pVariant->getCost(); }
		int				getWeight() const { return pVariant->getWeight(); }
		const std::string&	getMechClass() const { return pVariant->getMechClass(); }
		int				getChassisID() const { return pVariant->chassis->ID; }
		int				getArmor() const { return pVariant->getArmor(); }
		int				getJumpRange() const { return pVariant->getJumpRange(); }
		int				getSpeed() const { return pVariant->getSpeed(); }
		std::optional<int> getDisplaySpeed() const { return pVariant->getDisplaySpeed(); }
		int				getVariantID() const { return pVariant->ID; }
		// UI-PROFILE-1: route through the variant's override-aware accessors.
		const std::string&	getSmallIconFileName() const { return pVariant->getSmallIconFileName(); }
		const std::string&	getMediumIconFileName() const { return pVariant->getMediumIconFileName(); }
		const std::string&	getLargeIconFileName() const { return pVariant->getLargeIconFileName(); }
		int				getComponentsWithLocation( long& count, long* IDArray, long* xLocationArray, long* yLocationArray )
		{
			return pVariant->getComponentsWithLocation( count, IDArray, xLocationArray, yLocationArray );
		}

		int				getComponents( long& count, long* IDArray )
		{
			return pVariant->getComponents( count, IDArray );
		}
		// BT2018-FIRST-CLASS P7: hardpoint keys aligned with getComponents (package chassis only).
		int				getPackageMounts( long& count, unsigned int* keys ) const
		{
			return pVariant->getPackageMounts( count, keys );
		}
		int				getComponentLocations( long& count, int* locations ) const
		{
			return pVariant->getComponentLocations( count, locations );
		}

		void			setVariant( LogisticsVariant* pVariant );

		int				getFitID() const { return pVariant->chassis->fitID; }
		long			save( FitIniFile& file, long count );

		void			setColors( unsigned long base, unsigned long high1, unsigned long high2 );
		void			getColors( unsigned long& base, unsigned long& high1, unsigned long& high2 ) const;
		int				getIconIndex() const { return pVariant->chassis->iconPictureIndex; }
		bool			isClanMech() const { return pVariant && pVariant->getHouseID() >= 4; }

		LogisticsVariant* getVariant() { return pVariant; }
		const LogisticsVariant* getVariant() const { return pVariant; }
		mc2::extra::Damage damage;	// what earlier missions left on it; always whole unless the campaign says Damage

	

	private:
		LogisticsVariant* pVariant;

		unsigned long	pilotID;
		int				forceGroup; // 0 if none, 1 if otherwise
		LogisticsPilot*	pilot;
		std::string		keptPilotKey;
		int				ID;
		long			baseColor;
		long			highlightColor1;
		long			highlightColor2;

		// DATA

		// HELPER FUNCTIONS

		// suppress these puppies
		LogisticsMech();
		LogisticsMech& operator=( const LogisticsMech& );

};


//*************************************************************************************************
#endif  // end of file ( LogisticsMech.h )
