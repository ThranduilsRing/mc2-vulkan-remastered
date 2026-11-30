/***************************************************************
* FILENAME: MainFrm.cpp
* DESCRIPTION: Implements the Editor main frame window.
* AUTHOR: Microsoft Corporation
* COPYRIGHT: Copyright (C) Microsoft Corporation. All rights reserved.
* DATE: 05/16/2026
* MODIFICATION: by Methuselas
* CHANGES: Remove temporary main-frame startup trace calls after port validation.
****************************************************************/

#include <cstdio>
// MainFrm.cpp : implementation of the MainFrame class
//

#include "stdafx.h"
#include "EditorMFC.h"

#include "MainFrm.h"
#include "EditorDebugView.h"


/////////////////////////////////////////////////////////////////////////////
// MainFrame

IMPLEMENT_DYNAMIC(MainFrame, CFrameWnd)

BEGIN_MESSAGE_MAP(MainFrame, CFrameWnd)
	//{{AFX_MSG_MAP(MainFrame)
	ON_WM_CREATE()
	ON_WM_SETFOCUS()
	ON_WM_CLOSE()
	ON_WM_WINDOWPOSCHANGING()
	//}}AFX_MSG_MAP
	ON_CBN_SELCHANGE(IDC_DEBUG_VIEW_COMBO, OnDebugViewChange)
	ON_BN_CLICKED(IDC_DEBUG_VIEW_SHOW, OnDebugViewShow)
END_MESSAGE_MAP()

static UINT indicators[] =
{
	ID_SEPARATOR,           // status line indicator
	ID_INDICATOR_CAPS,
	ID_INDICATOR_NUM,
	ID_INDICATOR_SCRL,
};

/////////////////////////////////////////////////////////////////////////////
// MainFrame construction/destruction

MainFrame::MainFrame()
{
}

MainFrame::~MainFrame()
{
}

int MainFrame::OnCreate(LPCREATESTRUCT lpCreateStruct)
{

	if (CFrameWnd::OnCreate(lpCreateStruct) == -1)
	{
		return -1;
	}

	// Create the real editor view first. Its constructor sets
	// EditorInterface::s_instance, which the editor startup path requires.
	if (!m_wndView.Create(nullptr, _T("EditorInterface"),
		WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_VSCROLL | WS_HSCROLL,
		CRect(0, 0, 0, 0), this, AFX_IDW_PANE_FIRST, nullptr))
	{
		TRACE0("Failed to create view window\n");
		return -1;
	}

	/*
	if (!m_wndToolBar.CreateEx(this) ||
		!m_wndToolBar.LoadToolBar(IDR_EDITOR_MENU))
	{
		TRACE0("Failed to create toolbar\n");
		return -1;      // fail to create
	}
	*/

	if (!m_wndDlgBar.Create(this, IDR_EDITOR_MENU, CBRS_ALIGN_TOP, AFX_IDW_DIALOGBAR))
	{
		TRACE0("Failed to create dialogbar\n");
		return -1;
	}

	/* mh: rebars don't seem to be supported under win95 */
#if 0
	if (!m_wndReBar.Create(this) ||
		/*!m_wndReBar.AddBar(&m_wndToolBar) ||*/
		!m_wndReBar.AddBar(&m_wndDlgBar))
	{
		TRACE0("Failed to create rebar\n");
		return -1;      // fail to create
	}
#endif

	// View dropdown (debug view modes) and the Show... category toggles, on the shared renderer state.
	EditorDebugView::Load();
	if (CComboBox* combo = static_cast<CComboBox*>(m_wndDlgBar.GetDlgItem(IDC_DEBUG_VIEW_COMBO)))
	{
		for (int i = 0; i < EditorDebugView::ModeCount(); ++i)
			combo->AddString(EditorDebugView::ModeLabel(i));
		combo->SetCurSel(EditorDebugView::CurrentMode());
	}

	if (!m_wndStatusBar.Create(this) ||
		!m_wndStatusBar.SetIndicators(indicators,
		  sizeof(indicators)/sizeof(UINT)))
	{
		TRACE0("Failed to create status bar\n");
		return -1;
	}

	RecalcLayout();
	DrawMenuBar();

	return 0;
}

void MainFrame::OnDebugViewChange()
{
	if (CComboBox* combo = static_cast<CComboBox*>(m_wndDlgBar.GetDlgItem(IDC_DEBUG_VIEW_COMBO)))
		EditorDebugView::SetMode(combo->GetCurSel());
	m_wndView.Invalidate(FALSE);
	m_wndView.SetFocus();   // the arrow keys keep driving the camera, not the dropdown
}

// Checkable list of the scene categories; picking one toggles it.
void MainFrame::OnDebugViewShow()
{
	CWnd* button = m_wndDlgBar.GetDlgItem(IDC_DEBUG_VIEW_SHOW);
	CMenu menu;
	if (!button || !menu.CreatePopupMenu()) return;
	for (int i = 0; i < EditorDebugView::CategoryCount(); ++i)
		menu.AppendMenu(MF_STRING | (EditorDebugView::CategoryVisible(i) ? MF_CHECKED : MF_UNCHECKED), i + 1, EditorDebugView::CategoryLabel(i));
	CRect rc;
	button->GetWindowRect(&rc);
	const int picked = static_cast<int>(menu.TrackPopupMenu(TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY, rc.left, rc.bottom, this));
	if (picked > 0) EditorDebugView::ToggleCategory(picked - 1);
	m_wndView.Invalidate(FALSE);
}

BOOL MainFrame::PreCreateWindow(CREATESTRUCT& cs)
{
	
	if( !CFrameWnd::PreCreateWindow(cs) )
		return FALSE;
//	cs.dwExStyle &= ~WS_EX_CLIENTEDGE;
	cs.lpszClass = AfxRegisterWndClass(0);
	cs.cx = GetSystemMetrics( SM_CXFULLSCREEN );;
	cs.cy = GetSystemMetrics( SM_CYFULLSCREEN );;
	cs.x = 0;
	cs.y = 0;
	// The dialog bar and view created in OnCreate move keyboard focus into the frame, which would
	// otherwise activate it; a no-activate frame can never become the foreground window.
	if (EditorBackgroundLaunch())
	{
		cs.dwExStyle |= WS_EX_NOACTIVATE;
		cs.x = cs.y = -32000;
	}
	return TRUE;
}

// Background launch: every move (create, restore, resize, and the minimize parking a frame without a
// taskbar button gets at the desktop's bottom-left) lands at (-32000,-32000), on no monitor.
void MainFrame::OnWindowPosChanging(WINDOWPOS *pos)
{
	CFrameWnd::OnWindowPosChanging(pos);
	if (EditorBackgroundLaunch() && !(pos->flags & SWP_NOMOVE))
		pos->x = pos->y = -32000;
}

/////////////////////////////////////////////////////////////////////////////
// MainFrame diagnostics

#ifdef _DEBUG
void MainFrame::AssertValid() const
{
	CFrameWnd::AssertValid();
}

void MainFrame::Dump(CDumpContext& dc) const
{
	CFrameWnd::Dump(dc);
}

#endif //_DEBUG

/////////////////////////////////////////////////////////////////////////////
// MainFrame message handlers
void MainFrame::OnSetFocus(CWnd* pOldWnd)
{
	// forward focus to the view window
	if (m_wndView.m_hWnd) {
		m_wndView.SetFocus();
	}
}

BOOL MainFrame::OnCmdMsg(UINT nID, int nCode, void* pExtra, AFX_CMDHANDLERINFO* pHandlerInfo)
{
	// let the view have first crack at the command
	if (m_wndView.OnCmdMsg(nID, nCode, pExtra, pHandlerInfo))
		return TRUE;

	// otherwise, do default handling
	return CFrameWnd::OnCmdMsg(nID, nCode, pExtra, pHandlerInfo);
}


LRESULT MainFrame::WindowProc(UINT message, WPARAM wParam, LPARAM lParam) 
{
	if ( message == WM_MOVE )
	{
		EditorInterface* editorInterface = EditorInterface::instance();
		if (editorInterface && editorInterface->GetSafeHwnd())
		{
			POINT tmp;
			tmp.x = LOWORD(lParam) + 30;
			tmp.y = HIWORD(lParam) + 30;

			editorInterface->ScreenToClient(&tmp);

			LPARAM lNewParam = tmp.y << 16 | tmp.x;

			editorInterface->SendMessage(WM_MOVE, wParam, lNewParam);
		}
	}
	return CFrameWnd::WindowProc(message, wParam, lParam);
}

void MainFrame::OnClose()
{
	int res = IDNO;
	if (EditorInterface::instance() && EditorInterface::instance()->ThisIsInitialized()
		&& EditorData::instance) {
		res = EditorInterface::instance()->PromptAndSaveIfNecessary();
	}
	if (IDCANCEL != res) {
		if (EditorInterface::instance()) {
			EditorInterface::instance()->SetBusyMode();
		}
		gos_TerminateApplication();
		PostQuitMessage(0);
		if (EditorInterface::instance()) {
			EditorInterface::instance()->UnsetBusyMode();
		}
	}
}
