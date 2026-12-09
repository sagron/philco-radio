#pragma once
// Copy to include/secrets.h (gitignored) and fill in.

#define WIFI_SSID "your-wifi"
#define WIFI_PASSWORD "your-wifi-password"

// Web UI / API password (user "shantyman"). Also used for OTA updates.
#define UI_PASSWORD "change-me"

// WiiM Amp Pro IP address. Give it a DHCP reservation in your router.
#define WIIM_HOST ""  // "" = the radio finds the WiiM by itself; or its address, e.g. "192.168.1.50"
