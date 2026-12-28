#ifndef MECHLABSCREEN_H
#define MECHLABSCREEN_H
class LogisticsMech;
#include <memory>
#include <optional>
/*************************************************************************************************\
MechLabScreen.h			: Interface for the MechLabScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#ifndef LOGISTICSSCREEN_H
#include"logisticsscreen.h"
#endif

#ifndef ATTRIBUTEMETER_H
#include"attributemeter.h"
#endif

#ifndef COMPONENTLISTBOX_H
#include"componentlistbox.h"
#endif

#ifndef SIMPLECAMERA_H
#include"simplecamera.h"
#endif

inline constexpr int MECH_LAB_ATTRIBUTE_METER_COUNT = 9;
class FitIniFile;
class LogisticsVariant;
class LogisticsComponent;
class LogisticsVariantDialog;
class LogisticsAcceptVariantDialog;
namespace mc2::mechlab_loc { template <class State> class UndoHistory; }
//*************************************************************************************************

/**************************************************************************************************
CLASS DESCRIPTION
MechLabScreen:
**************************************************************************************************/
class MechLabScreen: public LogisticsScreen
{
	public:

		MechLabScreen();
		virtual ~MechLabScreen();

		int init( FitIniFile& );

		virtual void begin();
		virtual void end();
		virtual void update();
		virtual void render(int xOffset, int yOffset);

		virtual int	handleMessage( unsigned long, unsigned long );

		void	setComponent( LogisticsComponent* pComponent, bool bMessageFromLB = 0 );
		int		addComponent( LogisticsComponent* pComponent, long& x, long& y, int panel = -1 );
		void	beginDrag( LogisticsComponent* pComponent );
		void	endDrag( );

		int		canAddComponent( LogisticsComponent* pComponent );
		void inspectComponent( LogisticsComponent* c );

		static MechLabScreen* instance() { return s_instance;}

		bool canRemoveComponent( LogisticsComponent* pComp );
		bool fixesElectronics() const { return fixedElectronics_; }


	private:

		MechLabScreen( const MechLabScreen& src );
		MechLabScreen& operator=( const MechLabScreen& echLabScreen );
		static MechLabScreen*	s_instance;

		static std::unique_ptr<LogisticsVariantDialog> saveDlg;
		static std::unique_ptr<LogisticsAcceptVariantDialog> acceptDlg;

		LogisticsVariantDialog*			pCurDialog;

		LogisticsVariant*	pVariant;
		LogisticsComponent*	pSelectedComponent;
		long				selI;
		long				selJ;
		int					dragBodyLocation = -1; // body location a location drag started from (-1: classic grid / no drag)

		ComponentIconListBox	componentListBox;
		aComboBox				variantList;
		aComboBox mechList;
		std::vector<LogisticsMech*> labMechs;
		aObject locationFrame;

		AttributeMeter attributeMeters[MECH_LAB_ATTRIBUTE_METER_COUNT];

		ComponentIcon componentIcons[128];
		long				componentCount;

		aObject				payloadIcon;

		ComponentIcon dragIcon;
		ComponentIcon headerIcon;

		LogisticsComponent*	pDragComponent;
		LogisticsComponent*	pCurComponent;
		LogisticsComponent* pInspectedComponent = nullptr;

		void showJumpJetItems( bool bShow );

		void updateDiagram();

		float originalCost;

		aObject				selRects[2][5];
		aObject				selJumpJetRect;
		aObject*			selRect;

		bool				bSaveDlg;
		bool				bLayoutConfirm = false;
		bool				pendingLocationView = false;
		bool				bDragLeft ;
		bool				fixedElectronics_ = false;

		SimpleCamera		mechCamera;	// MECHLAB-3D-1: the posed 3D mech behind the weapon grid (replaces the Static50-53 silhouette)

		std::string			varName;


		float				countDownTime;
		float				curCount;
		float				previousAmount;
		float				oldCBillsAmount;

		float				oldHeat;
		float				heatTime;
		bool				flashHeatRange;

		float				oldArmor;
		float				newArmor;
		float				armorTime;

		bool				bErrorDlg;


		// MECHLAB-LOC-1: location view (package chassis); layout + hit rects in mechlab_loc_layout.h
		bool	locationViewActive() const;
		void	updateLocationInput();
		void	drawLocationView( float tbSx, float tbSy, float tbOx, float tbOy, int xOffset, int yOffset );
		struct PlacedAt { long x = -1; long y = -1; };
		std::optional<PlacedAt>	placeInPanel( LogisticsComponent* pComponent, int panel );
		void	endDragLocation();
		void	setLocationView( bool on );
		void	applyLocationView( bool on );

		// MECHLAB-UNDO-1: snapshot history, stock reset and the hovered list part's projected heat/weight.
		void	undoLastChange();
		void	resetToStockFit();
		void	finishDragUndo();
		std::unique_ptr<mc2::mechlab_loc::UndoHistory<LogisticsVariant>> undoHistory_;
		std::unique_ptr<LogisticsVariant> dragUndoBefore_;
		LogisticsComponent* pListHover = nullptr;
		bool	ctrlZWasDown = false;

		// HELPER FUNCTIONS
		bool fixedPart( const LogisticsComponent* pComp ) const;
		void getMouseDiagramCoords( long& x, long& y );
		void getMouseDiagramCoords( long screenX, long screenY, long& x, long& y );

		void	diagramToScreen( long i, long j, long& x, long& y  );
		int		selectFirstDiagramComponent();
		int		selectFirstLBComponent();
		void	updateDiagramInput();
		void	swapVariant();
		void	updateHeatMeter();
		void	updateArmorMeter();
		void	removeComponent( long i, long j );



};


//*************************************************************************************************
#endif  // end of file ( MechLabScreen.h )
