#ifndef AA_PROTOCOL_H
#define AA_PROTOCOL_H

#include <Arduino.h>
#include <vector>

// ==============================================================================
// ANDROID AUTO WIRELESS CONFIGURATION
// Override locally in gitignored include/config.h (see include/config.example.h).
// ==============================================================================
#if __has_include("config.h")
#include "config.h"
#endif

#ifndef AA_BT_DEVICE_NAME
#define AA_BT_DEVICE_NAME    "WirelessAA-Trigger"
#endif
#ifndef AA_WIFI_SSID
#define AA_WIFI_SSID         "DIRECT-WirelessAA"
#endif
#ifndef AA_WIFI_PASSPHRASE
#define AA_WIFI_PASSPHRASE   "CHANGE_ME"
#endif
#ifndef AA_WIFI_BSSID
#define AA_WIFI_BSSID        "00:00:00:00:00:00"
#endif
#ifndef AA_HU_IP
#define AA_HU_IP             "192.168.4.1"
#endif
#ifndef AA_HU_PORT
#define AA_HU_PORT           5277
#endif

// Official Android Auto Wireless 128-bit Bluetooth Service UUID
// 4de17a00-52cb-11e6-bdf4-0800200c9a66
const uint8_t AA_SERVICE_UUID[16] = {
    0x4d, 0xe1, 0x7a, 0x00, 0x52, 0xcb, 0x11, 0xe6,
    0xbd, 0xf4, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66
};

// Bluetooth Class of Device (COD): Audio / Car Audio / Handsfree
// Major Service: Telephony (0x400000), Audio (0x200000), Capturing (0x080000), Rendering (0x040000) -> 0x6C0000
// Major Device: Audio / Video (0x0400)
// Minor Device: Car Audio (0x08 << 2 = 0x20)
// Total COD: 0x6C0420 (Automotive Head Unit with Hands-Free Profile & Audio)
#define COD_CAR_AUDIO_HANDSFREE 0x6C0420

// Android Auto Wireless RFCOMM Message IDs
enum AAMessageId : uint16_t {
    MSG_WIFI_START_REQUEST  = 1, // HU -> Phone: Tells phone where AA TCP server is listening
    MSG_WIFI_INFO_REQUEST   = 2, // Phone -> HU: Queries Wi-Fi credentials
    MSG_WIFI_INFO_RESPONSE  = 3, // HU -> Phone: Returns SSID, password, BSSID
    MSG_WIFI_START_RESPONSE = 7, // Phone -> HU: Acknowledges start request
    MSG_WIFI_CONNECT_STATUS = 6  // Phone -> HU: Reports Wi-Fi connection result
};

// ==============================================================================
// PROTOBUF & PACKET ENCODING HELPERS
// ==============================================================================

inline void writeVarint(std::vector<uint8_t>& buf, uint32_t value) {
    while (value >= 0x80) {
        buf.push_back((uint8_t)(value | 0x80));
        value >>= 7;
    }
    buf.push_back((uint8_t)value);
}

inline void writeStringField(std::vector<uint8_t>& buf, uint32_t fieldNumber, const String& str) {
    uint32_t tag = (fieldNumber << 3) | 2; // wire type 2 = length-delimited
    writeVarint(buf, tag);
    writeVarint(buf, str.length());
    for (size_t i = 0; i < str.length(); i++) {
        buf.push_back((uint8_t)str[i]);
    }
}

inline void writeUintField(std::vector<uint8_t>& buf, uint32_t fieldNumber, uint32_t value) {
    uint32_t tag = (fieldNumber << 3) | 0; // wire type 0 = varint
    writeVarint(buf, tag);
    writeVarint(buf, value);
}

// Builds the framed packet: [2 bytes length] [2 bytes msg_id] [payload]
inline std::vector<uint8_t> framePacket(uint16_t messageId, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> packet;
    uint16_t length = payload.size();

    packet.push_back((uint8_t)((length >> 8) & 0xFF));
    packet.push_back((uint8_t)(length & 0xFF));
    packet.push_back((uint8_t)((messageId >> 8) & 0xFF));
    packet.push_back((uint8_t)(messageId & 0xFF));
    packet.insert(packet.end(), payload.begin(), payload.end());
    return packet;
}

// Stage 1: Build WifiStartRequest
// message WifiStartRequest {
//   string ip_address = 1;
//   uint32 port = 2;
// }
inline std::vector<uint8_t> buildWifiStartRequest(const String& ip = AA_HU_IP, uint32_t port = AA_HU_PORT) {
    std::vector<uint8_t> payload;
    writeStringField(payload, 1, ip);
    writeUintField(payload, 2, port);
    return framePacket(MSG_WIFI_START_REQUEST, payload);
}

// Stage 3: Build WifiInfoResponse
// message WifiInfoResponse {
//   string ssid = 1;
//   string key = 2;
//   string bssid = 3;
//   uint32 security_mode = 4;    // 8 = WPA2_PERSONAL
//   uint32 access_point_type = 5; // 1 = STATIC
// }
inline std::vector<uint8_t> buildWifiInfoResponse(
    const String& ssid = AA_WIFI_SSID,
    const String& key = AA_WIFI_PASSPHRASE,
    const String& bssid = AA_WIFI_BSSID
) {
    std::vector<uint8_t> payload;
    writeStringField(payload, 1, ssid);
    writeStringField(payload, 2, key);
    writeStringField(payload, 3, bssid);
    writeUintField(payload, 4, 8); // WPA2_PERSONAL
    writeUintField(payload, 5, 1); // AccessPointType: STATIC
    return framePacket(MSG_WIFI_INFO_RESPONSE, payload);
}

#endif // AA_PROTOCOL_H
