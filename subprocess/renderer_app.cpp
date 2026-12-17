#include <windows.h>

#include "subprocess/renderer_app.h"

#include "chronos_ext_messages.h"

namespace
{

// Implements the ChronosExt_* JavaScript functions.
//
// ChronosExt_DlgLogin and ChronosExt_DlgPWChange return a Promise, which is
// resolved with the JSON string of the input values when the user clicks OK,
// or with undefined when the dialog is canceled. The dialog itself is shown
// by the browser process.
class ChronosExtHandler : public CefV8Handler
{
public:
	explicit ChronosExtHandler(CefRefPtr<RendererApp> app) : m_app(app) {}

	bool Execute(const CefString& name,
		     CefRefPtr<CefV8Value> object,
		     const CefV8ValueList& arguments,
		     CefRefPtr<CefV8Value>& retval,
		     CefString& exception) override
	{
		CefRefPtr<CefV8Context> context = CefV8Context::GetCurrentContext();
		CefRefPtr<CefFrame> frame = context ? context->GetFrame() : nullptr;
		if (!frame)
			return false;

		size_t requiredArgs = 0;
		if (name == CHRONOS_EXT_MSG_DLG_LOGIN)
			requiredArgs = 3;
		else if (name == CHRONOS_EXT_MSG_DLG_PWCHANGE)
			requiredArgs = 4;
		else if (name == CHRONOS_EXT_MSG_APP_ACTIVE)
			requiredArgs = 1;
		else
			return false;

		if (arguments.size() != requiredArgs)
		{
			exception = "Mismatched parameters.";
			return true;
		}
		for (const auto& arg : arguments)
		{
			if (!arg->IsString())
			{
				exception = "Mismatched parameters.";
				return true;
			}
		}

		CefRefPtr<CefProcessMessage> msg = CefProcessMessage::Create(name);
		CefRefPtr<CefListValue> args = msg->GetArgumentList();
		if (name == CHRONOS_EXT_MSG_APP_ACTIVE)
		{
			// Activating the window is done by the browser process.
			args->SetString(0, arguments[0]->GetStringValue());
			frame->SendProcessMessage(PID_BROWSER, msg);
			retval = CefV8Value::CreateBool(true);
			return true;
		}

		CefRefPtr<CefV8Value> promise = CefV8Value::CreatePromise();
		const int requestId = m_app->AddPendingRequest(context, promise);
		args->SetInt(0, requestId);
		for (size_t i = 0; i < arguments.size(); i++)
		{
			args->SetString(i + 1, arguments[i]->GetStringValue());
		}
		frame->SendProcessMessage(PID_BROWSER, msg);
		retval = promise;
		return true;
	}

private:
	CefRefPtr<RendererApp> m_app;
	IMPLEMENT_REFCOUNTING(ChronosExtHandler);
};

void SendPid(CefRefPtr<CefFrame> frame)
{
	CefRefPtr<CefProcessMessage> msg = CefProcessMessage::Create(CHRONOS_MSG_SET_PID);
	msg->GetArgumentList()->SetInt(0, static_cast<int>(::GetCurrentProcessId()));
	frame->SendProcessMessage(PID_BROWSER, msg);
}

} // namespace

void RendererApp::OnBrowserCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> extra_info)
{
	if (browser)
	{
		CefRefPtr<CefFrame> frame = browser->GetMainFrame();
		if (frame)
			SendPid(frame);
	}
}

void RendererApp::OnContextCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context)
{
	CefRefPtr<CefV8Value> global = context->GetGlobal();
	CefRefPtr<CefV8Handler> handler = new ChronosExtHandler(this);
	for (const char* name : {CHRONOS_EXT_MSG_DLG_LOGIN, CHRONOS_EXT_MSG_DLG_PWCHANGE, CHRONOS_EXT_MSG_APP_ACTIVE})
	{
		global->SetValue(name, CefV8Value::CreateFunction(name, handler), V8_PROPERTY_ATTRIBUTE_NONE);
	}
}

void RendererApp::OnContextReleased(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context)
{
	// Drop the requests whose context has gone away.
	for (auto it = m_pending.begin(); it != m_pending.end();)
	{
		if (it->second.context->IsSame(context))
			it = m_pending.erase(it);
		else
			++it;
	}
}

int RendererApp::AddPendingRequest(CefRefPtr<CefV8Context> context, CefRefPtr<CefV8Value> promise)
{
	const int requestId = m_nextRequestId++;
	m_pending[requestId] = PendingRequest{context, promise};
	return requestId;
}

bool RendererApp::OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
					   CefRefPtr<CefFrame> frame,
					   CefProcessId source_process,
					   CefRefPtr<CefProcessMessage> message)
{
	const CefString name = message->GetName();
	if (name == CHRONOS_MSG_GET_PID)
	{
		CefRefPtr<CefListValue> args = message->GetArgumentList();
		const int currentPid = static_cast<int>(::GetCurrentProcessId());
		if (frame && !(args->GetType(0) == VTYPE_INT && args->GetInt(0) == currentPid))
			SendPid(frame);
		return true;
	}
	if (name == CHRONOS_EXT_MSG_RESULT)
	{
		CefRefPtr<CefListValue> args = message->GetArgumentList();
		auto it = m_pending.find(args->GetInt(0));
		if (it == m_pending.end())
			return true;
		PendingRequest request = it->second;
		m_pending.erase(it);
		if (!request.context->IsValid() || !request.context->Enter())
			return true;
		if (args->GetBool(1))
			request.promise->ResolvePromise(CefV8Value::CreateString(args->GetString(2)));
		else
			request.promise->ResolvePromise(CefV8Value::CreateUndefined());
		request.context->Exit();
		return true;
	}
	return false;
}
