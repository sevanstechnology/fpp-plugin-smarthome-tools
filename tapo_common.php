<?php
// The Tapo account is stored only as the hashes a device checks when it logs
// in (see src/core/Klap.h and src/core/Tpap.h), never as the password:
//   TapoAuthV2   = base64(sha256(sha1(email) . sha1(password)))  Tapo devices
//   TapoAuthV1   = base64(md5(md5(email) . md5(password)))       Kasa devices on KLAP
//   TapoAuthTpap = base64(sha1(password))                         devices on TPAP
// TPAP devices (TP-Link's newest login) ask for the password as its SHA-1
// ("password_shadow" 2) and run it through PBKDF2 with their own salt, so
// that SHA-1 is the least this box can keep. Unlike the others it is not
// mixed with the email, so a weak password could be guessed back from it.
// The hashes still let this box control the devices on the LAN, but the Tapo
// account password (which also opens the Tapo cloud and app) is not kept here.

$tapoPluginName = "fpp-plugin-smarthome-tools";
// The TP-Link plugin this one replaces kept the account under its own name.
$tapoOldPluginName = "fpp-plugin-tplink";

// FPP writes a plugin's settings as `Name = "value"` lines.
function tapoReadSettingsFile($file) {
    $out = array();
    if (!is_readable($file)) {
        return $out;
    }
    foreach (file($file, FILE_IGNORE_NEW_LINES) as $line) {
        $eq = strpos($line, '=');
        if ($eq === false) {
            continue;
        }
        $k = trim(substr($line, 0, $eq));
        $v = trim(substr($line, $eq + 1));
        if (strlen($v) >= 2 && $v[0] == '"' && substr($v, -1) == '"') {
            $v = substr($v, 1, -1);
        }
        $out[$k] = $v;
    }
    return $out;
}

// The saved account settings (TapoUsername, TapoAuthV1, TapoAuthV2): this
// plugin's own, or else the old TP-Link plugin's.
function tapoAccountSettings($configDir) {
    global $tapoPluginName, $tapoOldPluginName;
    $s = tapoReadSettingsFile($configDir . "/plugin." . $tapoPluginName);
    if (empty($s['TapoAuthV2']) && empty($s['TapoAuthV1']) && empty($s['TapoAuthTpap'])) {
        $old = tapoReadSettingsFile($configDir . "/plugin." . $tapoOldPluginName);
        foreach (array('TapoUsername', 'TapoAuthV1', 'TapoAuthV2', 'TapoPassword') as $k) {
            if (isset($old[$k]) && !isset($s[$k])) {
                $s[$k] = $old[$k];
            }
        }
    }
    return $s;
}

// Copies an account saved by the old TP-Link plugin into this plugin's
// settings, once. Returns the settings to use.
function tapoMigrateAccount($configDir, $current) {
    global $tapoPluginName;
    if (!empty($current['TapoAuthV2']) || !empty($current['TapoAuthV1']) || !empty($current['TapoAuthTpap'])) {
        return $current;
    }
    $s = tapoAccountSettings($configDir);
    foreach (array('TapoUsername', 'TapoAuthV1', 'TapoAuthV2') as $k) {
        if (!empty($s[$k])) {
            WriteSettingToFile($k, $s[$k], $tapoPluginName);
            $current[$k] = $s[$k];
        }
    }
    if (!empty($s['TapoPassword']) && empty($current['TapoPassword'])) {
        $current['TapoPassword'] = $s['TapoPassword'];
    }
    return $current;
}

function tapoAuthHashes($email, $password) {
    return array(
        "TapoAuthV1" => base64_encode(md5(md5($email, true) . md5($password, true), true)),
        "TapoAuthV2" => base64_encode(hash('sha256', sha1($email, true) . sha1($password, true), true)),
        "TapoAuthTpap" => base64_encode(sha1($password, true)),
    );
}

function tapoForgetSetting($name) {
    global $tapoPluginName;
    if (function_exists('DeleteSettingFromFile')) {
        DeleteSettingFromFile($name, $tapoPluginName);
    } else {
        WriteSettingToFile($name, "", $tapoPluginName);
    }
}

// Saves the account as hashes and removes any stored password.
function tapoSaveAccount($email, $password) {
    global $tapoPluginName;
    $ok = WriteSettingToFile("TapoUsername", $email, $tapoPluginName) !== false;
    foreach (tapoAuthHashes($email, $password) as $k => $v) {
        $ok = (WriteSettingToFile($k, $v, $tapoPluginName) !== false) && $ok;
    }
    tapoForgetSetting("TapoPassword");
    return $ok;
}

// Removes "username"/"password" from the device list an older version wrote.
function tapoStripEntryCredentials($cfgFile) {
    if (!file_exists($cfgFile)) {
        return;
    }
    $json = json_decode(file_get_contents($cfgFile), true);
    if (!is_array($json)) {
        return;
    }
    $changed = false;
    foreach ($json as $i => $entry) {
        if (is_array($entry) && (array_key_exists("username", $entry) || array_key_exists("password", $entry))) {
            unset($json[$i]["username"]);
            unset($json[$i]["password"]);
            $changed = true;
        }
    }
    if ($changed && @file_put_contents($cfgFile, json_encode(array_values($json), JSON_PRETTY_PRINT)) === false) {
        error_log("fpp-plugin-smarthome-tools: could not remove the old Tapo passwords from $cfgFile");
    }
}
