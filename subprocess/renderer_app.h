#pragma once

#include <map>

#include "subprocess/cef_headers.h"

// CefApp for the renderer process.
//
// This runs in the sandboxed renderer process, where Win32 UI APIs
// (user32/gdi32) are not available. Do not use MFC or any UI API here.
class RendererApp : public CefApp, public CefRenderProcessHandler
{
public:
	RendererApp() = default;

	// CefApp
	CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return this; }

	// CefRenderProcessHandler
	void OnBrowserCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> extra_info) override;
	void OnContextCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) override;
	void OnContextReleased(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) override;
	bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
				      CefRefPtr<CefFrame> frame,
				      CefProcessId source_process,
				      CefRefPtr<CefProcessMessage> message) override;

	// Register a pending ChronosExt_* call. Returns its request id.
	int AddPendingRequest(CefRefPtr<CefV8Context> context, CefRefPtr<CefV8Value> promise);

private:
	struct PendingRequest
	{
		CefRefPtr<CefV8Context> context;
		CefRefPtr<CefV8Value> promise;
	};
	// Accessed only on the renderer main thread.
	std::map<int, PendingRequest> m_pending;
	int m_nextRequestId = 1;

	IMPLEMENT_REFCOUNTING(RendererApp);
	DISALLOW_COPY_AND_ASSIGN(RendererApp);
};
