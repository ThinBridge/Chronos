#pragma once

// Process messages used to implement the ChronosExt_* JavaScript functions.
//
// The JavaScript functions are registered in the (sandboxed) renderer process
// by ChronosN.dll (subprocess/renderer_app.cpp). Since a sandboxed renderer
// cannot use Win32 UI APIs, the renderer forwards each call to the browser
// process (ChronosApp.dll, client_handler.cpp), which shows the dialog and
// sends the result back.
//
// Renderer -> Browser
//   CHRONOS_EXT_MSG_DLG_LOGIN     [0] int request_id, [1] text, [2] caption, [3] parent HWND
//   CHRONOS_EXT_MSG_DLG_PWCHANGE  [0] int request_id, [1] id, [2] text, [3] caption, [4] parent HWND
//   CHRONOS_EXT_MSG_APP_ACTIVE    [0] parent HWND
// Browser -> Renderer
//   CHRONOS_EXT_MSG_RESULT        [0] int request_id, [1] bool ok, [2] JSON string (when ok)
#define CHRONOS_EXT_MSG_DLG_LOGIN "ChronosExt_DlgLogin"
#define CHRONOS_EXT_MSG_DLG_PWCHANGE "ChronosExt_DlgPWChange"
#define CHRONOS_EXT_MSG_APP_ACTIVE "ChronosExt_AppActive"
#define CHRONOS_EXT_MSG_RESULT "ChronosExt_Result"

// Renderer <-> Browser messages to tell the renderer process id.
#define CHRONOS_MSG_GET_PID "GET_PID"
#define CHRONOS_MSG_SET_PID "SET_PID"

// The DLL that implements the browser process (MFC application). It is loaded
// by ChronosN.dll only in the browser process.
#define CHRONOS_APP_DLL_NAME L"ChronosApp.dll"
#define CHRONOS_APP_ENTRY_NAME "ChronosAppMain"
typedef int (*ChronosAppMainFunc)(HINSTANCE hInstance, LPWSTR lpCmdLine, int nCmdShow, void* sandbox_info);
