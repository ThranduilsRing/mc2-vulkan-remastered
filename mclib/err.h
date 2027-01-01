//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
//***************************************************************************
//
//								ERR.H
//
//***************************************************************************

#ifndef ERR_H
#define	ERR_H
#include "mc2_czstring.h"

//***************************************************************************

// Fatal and Assert call STOP: they return. The caller must still handle the failure.
void Fatal (long errCode, mc2::czstring errMessage);

void Assert (bool test, long errCode, mc2::czstring errMessage);

//***************************************************************************

#endif
