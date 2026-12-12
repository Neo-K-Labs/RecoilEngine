/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

#include "System/Platform/WindowManagerHelper.h"
#include <SDL_video.h>
#include <SDL_syswm.h>
#include <CoreGraphics/CGGeometry.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "Rendering/GL/MacEGLBridge.h"
#ifdef MAC_EGL_BRIDGE_AVAILABLE
#include <filesystem>
#include "System/Config/ConfigHandler.h"
#include "System/Config/ConfigSource.h"
#include "System/Log/ILog.h"
#endif


namespace WindowManagerHelper {

void BlockCompositing(SDL_Window* window)
{
	//FIXME implement?
}


int GetWindowState(SDL_Window* window)
{
	return SDL_GetWindowFlags(window);
}


template<typename R = id, typename... Args>
static R Send(id object, const char* selector, Args... args)
{
	return reinterpret_cast<R (*)(id, SEL, Args...)>(objc_msgSend)(object, sel_registerName(selector), args...);
}

#ifdef MAC_EGL_BRIDGE_AVAILABLE
static id String(const char* value)
{
	return Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", value);
}

static void ApplyDisplaySetting(id, SEL, id notification)
{
	id data = Send(notification, "userInfo");
	id key = Send(data, "objectForKey:", String("key"));
	id request = Send(data, "objectForKey:", String("request"));
	id value = Send(data, "objectForKey:", String("value"));
	id stringClass = reinterpret_cast<id>(objc_getClass("NSString"));
	if (!Send<bool>(key, "isKindOfClass:", stringClass) || !Send<bool>(request, "isKindOfClass:", stringClass) ||
		!Send<bool>(value, "isKindOfClass:", reinterpret_cast<id>(objc_getClass("NSNumber"))))
		return;

	const char* name = Send<const char*>(key, "UTF8String");
	const double setting = Send<double>(value, "doubleValue");
	const bool sensitivity = std::strcmp(name, "MacTrackpadPanSpeed") == 0 || std::strcmp(name, "MacTrackpadZoomSpeed") == 0 ||
		std::strcmp(name, "MacTrackpadTiltSpeed") == 0;
	if (sensitivity) {
		if (!(setting >= 0.05 && setting <= 10))
			return;
	} else if (!std::isfinite(setting) || setting != std::trunc(setting) || setting < -1 || setting > INT32_MAX) {
		return;
	} else if (std::strcmp(name, "MacRetinaMode") == 0) {
		if (MacEGLBridge::GetRetinaMode() == 0 || setting < 1 || setting > 2)
			return;
	} else if (std::strcmp(name, "MacFPSLimit") == 0) {
		if (setting != -1 && setting != 0 && setting != 30 && setting != 60 && setting != 120)
			return;
	} else if (std::strcmp(name, "MacMapCacheMiB") == 0 || std::strcmp(name, "MacMapCacheDays") == 0) {
		if (setting < 0)
			return;
	} else {
		const bool toggle = std::strcmp(name, "MacGPUSharing") == 0 || std::strcmp(name, "MacHDR") == 0 ||
			std::strcmp(name, "MacDisplayLink") == 0 || std::strcmp(name, "MacMetalFXSpatial") == 0 ||
			std::strcmp(name, "MacTrackpadEnabled") == 0 || std::strcmp(name, "MacTrackpadThreeFingerTilt") == 0 ||
			std::strcmp(name, "MacTrackpadInvertPan") == 0 || std::strcmp(name, "MacTrackpadMomentum") == 0 ||
			std::strcmp(name, "MacStreamMaps") == 0 ||
			std::strcmp(name, "MacAutomaticCrashReporting") == 0 || std::strcmp(name, "MacAutomaticErrorReporting") == 0 ||
			std::strcmp(name, "MacReportReplay") == 0 || std::strcmp(name, "MacReportLogs") == 0 ||
			std::strcmp(name, "MacReportScreenshot") == 0 || std::strcmp(name, "MacReportConfiguration") == 0;
		if (!toggle || (setting != 0 && setting != 1))
			return;
	}

	const std::string text = sensitivity ? std::to_string(setting) : std::to_string(static_cast<int>(setting));
	configHandler->SetString(name, text);
	// Chobby can start a match with its own temporary config file.
	const auto profileConfig = std::filesystem::path(std::getenv("ZEROK_DISPLAY_SETTINGS_ID")) / "springsettings.cfg";
	std::error_code error;
	if (!std::filesystem::equivalent(configHandler->GetConfigFile(), profileConfig, error)) {
		FileConfigSource profileSettings(profileConfig.string());
		profileSettings.SetString(name, text);
	}
	LOG("[MacDisplaySettings] Applied %s = %s", name, text.c_str());
	id info = Send(reinterpret_cast<id>(objc_getClass("NSDictionary")), "dictionaryWithObject:forKey:", request, String("request"));
	id center = Send(reinterpret_cast<id>(objc_getClass("NSDistributedNotificationCenter")), "defaultCenter");
	Send<void>(center, "postNotificationName:object:userInfo:deliverImmediately:",
		String("org.zerok.macos.displaySettingApplied"), Send(notification, "object"), info, true);
}

void ObserveDisplaySettings()
{
	const char* profile = std::getenv("ZEROK_DISPLAY_SETTINGS_ID");
	if (profile == nullptr)
		return;

	Class type = objc_allocateClassPair(objc_getClass("NSObject"), "ZeroKDisplaySettingsTarget", 0);
	class_addMethod(type, sel_registerName("applyDisplaySetting:"), reinterpret_cast<IMP>(ApplyDisplaySetting), "v@:@");
	objc_registerClassPair(type);
	id target = Send(Send(reinterpret_cast<id>(type), "alloc"), "init");
	id center = Send(reinterpret_cast<id>(objc_getClass("NSDistributedNotificationCenter")), "defaultCenter");
	Send<void>(center, "addObserver:selector:name:object:", target, sel_registerName("applyDisplaySetting:"),
		String("org.zerok.macos.setDisplaySetting"), String(profile));
}
#endif

// The launcher owns Sparkle; route this engine menu action to that launch only.
static void PostUpdateRequest(const char* notificationName)
{
	const char* requestID = std::getenv("ZEROK_UPDATE_REQUEST_ID");
	if (requestID == nullptr)
		return;
	id name = Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", notificationName);
	id object = Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", requestID);
	id center = Send(reinterpret_cast<id>(objc_getClass("NSDistributedNotificationCenter")), "defaultCenter");
	Send<void>(center, "postNotificationName:object:userInfo:deliverImmediately:", name, object, static_cast<id>(nullptr), true);
}

static id automaticChecksItem = nullptr;

static void CheckForUpdates(id, SEL, id)
{
	PostUpdateRequest("org.zerok.macos.checkForUpdates");
}

static void ToggleAutomaticChecks(id, SEL, id)
{
	PostUpdateRequest("org.zerok.macos.toggleAutomaticChecks");
}

static void AutomaticChecksChanged(id, SEL, id notification)
{
	id enabled = Send(Send(notification, "userInfo"), "objectForKey:",
		Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", "enabled"));
	Send<void>(automaticChecksItem, "setState:", Send<bool>(enabled, "boolValue") ? static_cast<long>(1) : static_cast<long>(0));
}

void AddUpdateMenuItem()
{
	if (std::getenv("ZEROK_UPDATE_REQUEST_ID") == nullptr)
		return;
	id app = Send(reinterpret_cast<id>(objc_getClass("NSApplication")), "sharedApplication");
	id menu = Send(Send(Send(app, "mainMenu"), "itemAtIndex:", static_cast<long>(0)), "submenu");
	if (menu == nullptr)
		return;
	static id target = [] {
		Class type = objc_allocateClassPair(objc_getClass("NSObject"), "ZeroKUpdateMenuTarget", 0);
		class_addMethod(type, sel_registerName("checkForUpdates:"), reinterpret_cast<IMP>(CheckForUpdates), "v@:@");
		class_addMethod(type, sel_registerName("toggleAutomaticChecks:"), reinterpret_cast<IMP>(ToggleAutomaticChecks), "v@:@");
		class_addMethod(type, sel_registerName("automaticChecksChanged:"), reinterpret_cast<IMP>(AutomaticChecksChanged), "v@:@");
		objc_registerClassPair(type);
		return Send(Send(reinterpret_cast<id>(type), "alloc"), "init");
	}();
	// Window recreation must not add duplicate menu items.
	if (Send<long>(menu, "indexOfItemWithTarget:andAction:", target, sel_registerName("checkForUpdates:")) >= 0)
		return;
	id title = Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", "Check for Updates…");
	id empty = Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", "");
	id item = Send(Send(reinterpret_cast<id>(objc_getClass("NSMenuItem")), "alloc"), "initWithTitle:action:keyEquivalent:", title, sel_registerName("checkForUpdates:"), empty);
	Send<void>(item, "setTarget:", target);
	Send<void>(menu, "insertItem:atIndex:", item, static_cast<long>(1));
	Send<void>(item, "release");
	id automaticTitle = Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", "Check Automatically");
	automaticChecksItem = Send(Send(reinterpret_cast<id>(objc_getClass("NSMenuItem")), "alloc"), "initWithTitle:action:keyEquivalent:", automaticTitle, sel_registerName("toggleAutomaticChecks:"), empty);
	Send<void>(automaticChecksItem, "setTarget:", target);
	const char* enabled = std::getenv("ZEROK_AUTOMATIC_UPDATE_CHECKS");
	Send<void>(automaticChecksItem, "setState:", static_cast<long>(enabled != nullptr && enabled[0] == '1'));
	Send<void>(menu, "insertItem:atIndex:", automaticChecksItem, static_cast<long>(2));
	id center = Send(reinterpret_cast<id>(objc_getClass("NSDistributedNotificationCenter")), "defaultCenter");
	id name = Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", "org.zerok.macos.automaticChecksChanged");
	id object = Send(reinterpret_cast<id>(objc_getClass("NSString")), "stringWithUTF8String:", std::getenv("ZEROK_UPDATE_REQUEST_ID"));
	Send<void>(center, "addObserver:selector:name:object:", target, sel_registerName("automaticChecksChanged:"), name, object);
	PostUpdateRequest("org.zerok.macos.requestAutomaticChecks");
}

bool GetMacNotchGeometry(SDL_Window* window, double& left, double& right, double& height)
{
	if (window == nullptr || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) == 0)
		return false;

	SDL_SysWMinfo info = {};
	SDL_VERSION(&info.version);
	if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_COCOA)
		return false;

	id nativeWindow = reinterpret_cast<id>(info.info.cocoa.window);
	id screen = Send(nativeWindow, "screen");
	if (screen == nullptr)
		return false;

	const CGRect frame = Send<CGRect>(screen, "frame");
	const CGRect nativeFrame = Send<CGRect>(nativeWindow, "frame");
	const CGRect leftArea = Send<CGRect>(screen, "auxiliaryTopLeftArea");
	const CGRect rightArea = Send<CGRect>(screen, "auxiliaryTopRightArea");
	int width, windowHeight;
	SDL_GetWindowSize(window, &width, &windowHeight);
	if (leftArea.size.width <= 0 || rightArea.size.width <= 0 ||
		std::abs(frame.origin.x - nativeFrame.origin.x) > 1 ||
		std::abs(frame.origin.y - nativeFrame.origin.y) > 1 ||
		std::abs(width - frame.size.width) > 1 || std::abs(windowHeight - frame.size.height) > 1)
		return false;

	left = leftArea.origin.x + leftArea.size.width - frame.origin.x;
	right = rightArea.origin.x - frame.origin.x;
	height = std::min(leftArea.size.height, rightArea.size.height);
	return left > 0 && right > left && right < width && height > 0 && height < windowHeight;
}

void SetWindowResizable(SDL_Window* window, bool resizable)
{
	//FIXME implement?
}


void LowerWindow(SDL_Window* window)
{
	//FIXME implement?
}


void SetNoInitialFocus(SDL_Window* window)
{
	//FIXME implement?
}


void DisableWindowGhosting()
{
	// no ghost windows on macOS
}

}; // namespace WindowManagerHelper
