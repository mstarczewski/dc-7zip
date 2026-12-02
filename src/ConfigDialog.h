#pragma once

#include "wcxplugin.h"

#include <optional>
#include <string>

struct PasswordPromptResult {
    std::string password;
    bool remember = false;
};

void showConfigDialog(HWND parentWin);

// Shows a native Qt6 password dialog (marshaled safely to the UI thread if called
// from a worker thread) with "Show password" and "Remember password (for TTL)" checkboxes.
// Returns std::nullopt if cancelled, or if Qt6 QApplication is not running (caller
// should fall back to Double Commander's Extension InputBox).
bool canShowQtPasswordDialog();
std::optional<PasswordPromptResult> showQtPasswordDialog(const std::string& archiveName,
                                                         const std::string& reason,
                                                         int cacheTtlSec,
                                                         bool defaultRemember);
