#pragma once
// Music library browsing: pick an album or song from a media server on the network or from the
// USB drive in the WiiM, and play it.
//
// Sources ("providers"):
//  - dlna: any UPnP/DLNA media server found on the network (Plex with its DLNA server turned on,
//          Jellyfin with the DLNA plugin, Emby, MiniDLNA, most NAS boxes). Played by handing the
//          WiiM an .m3u served from here (setPlayerCmd:m3u:play).
//  - usb:  the drive plugged into the WiiM (getLocalPlayList / getFileInfo / playLocalList).
// Room for more kinds later (Plex's own API, Subsonic/Navidrome) behind the same requests.
//
// Requests run on a small task of their own (a browse can take a second) and are answered
// through /api/lib: each request returns a number, and the result carries the number it answers.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace library {

void begin();

// Each returns the request number (0 if the queue is full).
uint32_t discover();                                            // find media servers
uint32_t addServer(const String& addr);     // IP, host[:port] or description URL (another VLAN); then rescans
uint32_t removeServer(const String& addr);
uint32_t browse(int server, const String& id, uint32_t start);  // "0" = the server's top level
uint32_t usbList();                                             // tracks on the WiiM's USB drive
uint32_t playDlna(int server, const String& containerId, uint32_t index);  // play from track `index`
uint32_t playUsb(uint32_t index);                                          // 1-based
// Quiet background checks; results land in state.usbDrive and state.mediaServers.
void checkUsb(bool thenPlay = false);  // thenPlay: switch to USB if a drive is there
void checkServers();

// The latest result (servers, the last browse or USB list), for /api/lib.
void toJson(JsonObject out);
// The playlist the WiiM fetches after playDlna.
String queueM3u(const String& token);  // the current queue, for the link the WiiM was given
void loop();                            // main loop: applies a source change made by a play request

}  // namespace library
