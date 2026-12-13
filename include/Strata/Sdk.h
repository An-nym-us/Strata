// Strata/Sdk.h
//
// The app author's C++ layer. Header-only and compiled into each app, so none
// of these types ever cross a binary boundary: everything is translated to the
// plain C contract in Abi.h at the edge.
//
// It is kept in parts by subject; this header brings them all in, in the order they build on each other.
#pragma once

#include "SdkText.h"
#include "SdkDates.h"
#include "SdkValue.h"
#include "SdkRecords.h"
#include "SdkEnv.h"
#include "SdkBoundary.h"
#include "SdkDeclare.h"
