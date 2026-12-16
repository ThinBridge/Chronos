#pragma once

// CEF headers, with code analysis warnings suppressed as in StdAfx.h of the
// main project (the build runs code analysis with /warnaserror).
#pragma warning(push, 0)
#include <codeanalysis/warnings.h>
#pragma warning(disable : ALL_CODE_ANALYSIS_WARNINGS)
#include "include/cef_app.h"
#include "include/cef_sandbox_win.h"
#include "include/cef_v8.h"
#pragma warning(pop)
