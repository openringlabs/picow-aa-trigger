/**
 * ==============================================================================
 * Wireless Android Auto Bluetooth RFCOMM & HFP Trigger (Raspberry Pi Pico W)
 * ==============================================================================
 * Target Hardware: Raspberry Pi Pico W (Infineon CYW43439 with Bluetooth Classic)
 *
 * ARCHITECTURE (Dual-Profile Wireless Android Auto Trigger):
 * 1. Bluetooth Classic Name: configured via AA_BT_DEVICE_NAME.
 * 2. Class of Device (COD): 0x6C0420 (Car Audio / Hands-Free Telephony).
 * 3. HFP (Hands-Free Profile) HF Unit on RFCOMM Channel 2:
 *    -> Satisfies Android OS telephony requirements ("Connected for calls").
 *    -> Handles AT SLC handshake (AT+BRSF, AT+CIND, AT+CMER) automatically via BTstack.
 * 4. Dedicated 128-bit Android Auto Wireless SDP Service on RFCOMM Channel 1:
 *    -> UUID: 4de17a00-52cb-11e6-bdf4-0800200c9a66 mapped to Channel 1.
 *    -> Android Auto detects car head unit, opens Channel 1, and starts handover.
 * 5. Secure Simple Pairing (SSP) "Just Works" auto-confirm & legacy PIN '0000' handler.
 * 6. Autonomous Android Auto Wireless Handshake State Machine on Channel 1:
 *    -> Transmits WifiStartRequest (AA_HU_IP : AA_HU_PORT)
 *    -> Transmits WifiInfoResponse (AA_WIFI_SSID / AA_WIFI_PASSPHRASE / AA_WIFI_BSSID)
 *    -> Responds to WifiInfoRequest and logs phone connection acknowledgements.
 * ==============================================================================
 */

#include <Arduino.h>
#include <SerialBT.h>
#include "aa_protocol.h"

#if __has_include(<btstack.h>)
#include <btstack.h>
#include <classic/sdp_util.h>
#include <bluetooth_sdp.h>
#include <classic/hfp_hf.h>
extern "C" void gap_set_class_of_device(uint32_t class_of_device);
#endif

// Android Auto Wireless 128-bit Service Class UUID
// 4de17a00-52cb-11e6-bdf4-0800200c9a66
static const uint8_t aa_service_uuid128[16] = {
    0x4d, 0xe1, 0x7a, 0x00, 0x52, 0xcb, 0x11, 0xe6,
    0xbd, 0xf4, 0x08, 0x00, 0x20, 0x0c, 0x9a, 0x66
};
static uint8_t aa_sdp_service_buffer[250];
static uint8_t hfp_service_buffer[150];

// State Tracking
enum TriggerState {
    STATE_IDLE_ADVERTISING,
    STATE_HFP_CONNECTED,
    STATE_AA_CHANNEL_OPEN,
    STATE_SENT_START_REQUEST,
    STATE_SENT_INFO_RESPONSE,
    STATE_HANDSHAKE_COMPLETE
};

volatile TriggerState currentState = STATE_IDLE_ADVERTISING;
uint32_t connectionStartTime = 0;
uint32_t lastInfoSentTime = 0;
uint32_t lastLedToggle = 0;
bool ledState = false;
bool wasAaConnected = false;
bool isHfpConnected = false;

// Forward Declarations
void printHexBuffer(const char* label, const uint8_t* buf, size_t len);
void sendWifiStart();
void sendWifiInfo();
void handleIncomingPacket(const uint8_t* data, size_t len);
void registerAndroidAutoSDP();
void registerHfpSDP();
void printStatusSummary();

static btstack_packet_callback_registration_t hci_event_callback_registration;

static void custom_hci_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) return;

    bd_addr_t event_addr;
    switch (hci_event_packet_get_type(packet)) {
        case HCI_EVENT_CONNECTION_REQUEST:
            hci_event_connection_request_get_bd_addr(packet, event_addr);
            Serial.printf("[BT HCI] >>> Incoming ACL connection request from: %s\n", bd_addr_to_str(event_addr));
            break;

        case HCI_EVENT_CONNECTION_COMPLETE:
            hci_event_connection_complete_get_bd_addr(packet, event_addr);
            Serial.printf("[BT HCI] *** Physical Bluetooth ACL link ESTABLISHED with: %s\n", bd_addr_to_str(event_addr));
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            Serial.println(F("[BT HCI] --- Physical Bluetooth ACL link DISCONNECTED."));
            isHfpConnected = false;
            wasAaConnected = false;
            currentState = STATE_IDLE_ADVERTISING;
            break;

        case HCI_EVENT_PIN_CODE_REQUEST:
            hci_event_pin_code_request_get_bd_addr(packet, event_addr);
            Serial.println(F("[BT] PIN code requested -> Auto-answering with '0000'"));
            gap_pin_code_response(event_addr, "0000");
            break;

        case HCI_EVENT_USER_CONFIRMATION_REQUEST:
            hci_event_user_confirmation_request_get_bd_addr(packet, event_addr);
            Serial.printf("[BT] SSP User Confirmation Request for %s -> Auto-Confirming (Just Works)!\n", bd_addr_to_str(event_addr));
            gap_ssp_confirmation_response(event_addr);
            break;

        case HCI_EVENT_USER_PASSKEY_REQUEST:
            hci_event_user_passkey_request_get_bd_addr(packet, event_addr);
            Serial.println(F("[BT] Passkey requested -> Responding 0"));
            gap_ssp_passkey_response(event_addr, 0);
            break;

        default:
            break;
    }
}

static void custom_hfp_hf_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *event, uint16_t event_size) {
    (void)channel;
    (void)event_size;
    if (packet_type != HCI_EVENT_PACKET) return;

    if (hci_event_packet_get_type(event) == HCI_EVENT_HFP_META) {
        uint8_t subevent = hci_event_hfp_meta_get_subevent_code(event);
        switch (subevent) {
            case HFP_SUBEVENT_SERVICE_LEVEL_CONNECTION_ESTABLISHED: {
                uint8_t status = hfp_subevent_service_level_connection_established_get_status(event);
                if (status == ERROR_CODE_SUCCESS) {
                    bd_addr_t ag_addr;
                    hfp_subevent_service_level_connection_established_get_bd_addr(event, ag_addr);
                    isHfpConnected = true;
                    if (currentState < STATE_HFP_CONNECTED) {
                        currentState = STATE_HFP_CONNECTED;
                    }
                    Serial.println(F("================================================================="));
                    Serial.printf("[HFP] *** HANDS-FREE TELEPHONY LINK ESTABLISHED with %s! ***\n", bd_addr_to_str(ag_addr));
                    Serial.println(F("[HFP] Phone verified head unit as Car Handsfree device."));
                    Serial.println(F("[HFP] Android Auto (Gearhead) will now launch RFCOMM channel 1!"));
                    Serial.println(F("================================================================="));
                } else {
                    Serial.printf("[HFP] Service level connection failed, status: 0x%02x\n", status);
                }
                break;
            }
            case HFP_SUBEVENT_SERVICE_LEVEL_CONNECTION_RELEASED:
                isHfpConnected = false;
                Serial.println(F("[HFP] Hands-Free Telephony link released."));
                break;
            default:
                break;
        }
    }
}

// Register Android Auto Wireless 128-bit Service Class UUID in SDP database (Channel 1)
void registerAndroidAutoSDP() {
    uint8_t *service = aa_sdp_service_buffer;
    memset(service, 0, sizeof(aa_sdp_service_buffer));
    uint8_t *attribute;

    de_create_sequence(service);

    de_add_number(service, DE_UINT, DE_SIZE_16, BLUETOOTH_ATTRIBUTE_SERVICE_RECORD_HANDLE);
    de_add_number(service, DE_UINT, DE_SIZE_32, 0x10002);

    de_add_number(service, DE_UINT, DE_SIZE_16, BLUETOOTH_ATTRIBUTE_SERVICE_CLASS_ID_LIST);
    attribute = de_push_sequence(service);
    {
        de_add_uuid128(attribute, (uint8_t*)aa_service_uuid128);
        de_add_number(attribute, DE_UUID, DE_SIZE_16, BLUETOOTH_SERVICE_CLASS_SERIAL_PORT);
    }
    de_pop_sequence(service, attribute);

    de_add_number(service, DE_UINT, DE_SIZE_16, 0x0003);
    de_add_uuid128(service, (uint8_t*)aa_service_uuid128);

    de_add_number(service, DE_UINT, DE_SIZE_16, BLUETOOTH_ATTRIBUTE_PROTOCOL_DESCRIPTOR_LIST);
    attribute = de_push_sequence(service);
    {
        uint8_t *l2cap = de_push_sequence(attribute);
        {
            de_add_number(l2cap, DE_UUID, DE_SIZE_16, BLUETOOTH_PROTOCOL_L2CAP);
        }
        de_pop_sequence(attribute, l2cap);

        uint8_t *rfcomm = de_push_sequence(attribute);
        {
            de_add_number(rfcomm, DE_UUID, DE_SIZE_16, BLUETOOTH_PROTOCOL_RFCOMM);
            de_add_number(rfcomm, DE_UINT, DE_SIZE_8, 1); // RFCOMM channel 1
        }
        de_pop_sequence(attribute, rfcomm);
    }
    de_pop_sequence(service, attribute);

    de_add_number(service, DE_UINT, DE_SIZE_16, BLUETOOTH_ATTRIBUTE_BROWSE_GROUP_LIST);
    attribute = de_push_sequence(service);
    {
        de_add_number(attribute, DE_UUID, DE_SIZE_16, BLUETOOTH_ATTRIBUTE_PUBLIC_BROWSE_ROOT);
    }
    de_pop_sequence(service, attribute);

    const char *name = "Android Auto Wireless";
    de_add_number(service, DE_UINT, DE_SIZE_16, 0x0100);
    de_add_data(service, DE_STRING, (uint16_t)strlen(name), (uint8_t*)name);

    sdp_register_service(service);
    Serial.println(F("[BT] Android Auto Wireless SDP Record registered on RFCOMM Channel 1."));
}

// Register Hands-Free Profile (HFP HF) SDP Record on Channel 2
void registerHfpSDP() {
    uint16_t hf_supported_features =
        (1 << HFP_HFSF_EC_NR_FUNCTION) |
        (1 << HFP_HFSF_THREE_WAY_CALLING) |
        (1 << HFP_HFSF_CLI_PRESENTATION_CAPABILITY) |
        (1 << HFP_HFSF_REMOTE_VOLUME_CONTROL);

    hfp_hf_init(2);
    hfp_hf_init_supported_features(hf_supported_features);
    hfp_hf_register_packet_handler(custom_hfp_hf_packet_handler);

    memset(hfp_service_buffer, 0, sizeof(hfp_service_buffer));
    hfp_hf_create_sdp_record(hfp_service_buffer, 0x10003, 2, "AA Handsfree", hf_supported_features, 0);
    sdp_register_service(hfp_service_buffer);
    Serial.println(F("[BT] HFP (Hands-Free Profile) SDP Record registered on RFCOMM Channel 2."));
}

void printStatusSummary() {
    Serial.println();
    Serial.println(F("================================================================="));
    Serial.println(F(" WIRELESS ANDROID AUTO BLUETOOTH TRIGGER (RASPBERRY PI PICO W)"));
    Serial.println(F("================================================================="));
    Serial.printf(" Bluetooth Device Name : %s\n", AA_BT_DEVICE_NAME);
    Serial.printf(" Bluetooth COD         : 0x%06X (Car Audio / Hands-Free Telephony)\n", COD_CAR_AUDIO_HANDSFREE);
    Serial.printf(" HFP Telephony Link    : %s\n", isHfpConnected ? "ESTABLISHED (Connected for calls)" : "WAITING");
    Serial.printf(" Target Wi-Fi SSID     : %s\n", AA_WIFI_SSID);
    Serial.printf(" Target Wi-Fi BSSID    : %s\n", AA_WIFI_BSSID);
    Serial.printf(" Target HU TCP Socket  : %s:%d\n", AA_HU_IP, AA_HU_PORT);
    Serial.printf(" Current State         : %d ", (int)currentState);
    switch (currentState) {
        case STATE_IDLE_ADVERTISING:   Serial.println(F("[IDLE_ADVERTISING - Waiting for phone]")); break;
        case STATE_HFP_CONNECTED:      Serial.println(F("[HFP_CONNECTED - Calls linked, awaiting AA RFCOMM]")); break;
        case STATE_AA_CHANNEL_OPEN:    Serial.println(F("[AA_CHANNEL_OPEN]")); break;
        case STATE_SENT_START_REQUEST: Serial.println(F("[SENT_START_REQUEST]")); break;
        case STATE_SENT_INFO_RESPONSE: Serial.println(F("[SENT_INFO_RESPONSE]")); break;
        case STATE_HANDSHAKE_COMPLETE: Serial.println(F("[HANDSHAKE_COMPLETE - Active Projection!]")); break;
    }
    Serial.printf(" AA RFCOMM Ch 1 Open   : %s\n", (SerialBT.availableForWrite() > 0) ? "YES" : "NO");
    Serial.printf(" Uptime                : %lu seconds\n", millis() / 1000);
    Serial.println(F("=================================================================\n"));
}

void setup() {
    pinMode(LED_BUILTIN, OUTPUT);
    digitalWrite(LED_BUILTIN, LOW);

    Serial.begin(115200);

    SerialBT.setName(AA_BT_DEVICE_NAME);
    SerialBT.begin();
    Serial.println(F("[*] Pico W SerialBT initialized successfully on RFCOMM Channel 1."));

#if defined(gap_set_class_of_device) || __has_include(<btstack.h>)
    gap_set_class_of_device(COD_CAR_AUDIO_HANDSFREE);
    Serial.println(F("[BT] BTstack Class of Device configured: 0x6C0420 (Car Audio / Telephony)"));

    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);

    hci_event_callback_registration.callback = &custom_hci_packet_handler;
    hci_add_event_handler(&hci_event_callback_registration);
    Serial.println(F("[BT] Auto-pairing & SSP Just-Works handler registered."));

    registerHfpSDP();
    registerAndroidAutoSDP();
#endif

    printStatusSummary();
    Serial.println(F("[*] Raspberry Pi Pico W Bluetooth Classic active."));
    Serial.printf("[*] Advertising as \"%s\". Ready for phone pairing.\n\n", AA_BT_DEVICE_NAME);
}

void loop() {
    uint32_t now = millis();
    bool isAaConnected = (SerialBT.availableForWrite() > 0);

    if (Serial.available()) {
        while (Serial.available()) Serial.read();
        printStatusSummary();
    }

    if (isAaConnected && !wasAaConnected) {
        wasAaConnected = true;
        currentState = STATE_AA_CHANNEL_OPEN;
        connectionStartTime = now;
        lastInfoSentTime = 0;
        Serial.println(F("================================================================="));
        Serial.println(F("[AA] PHONE CONNECTED TO ANDROID AUTO RFCOMM CHANNEL 1!"));
        Serial.println(F("================================================================="));
    } else if (!isAaConnected && wasAaConnected) {
        wasAaConnected = false;
        currentState = isHfpConnected ? STATE_HFP_CONNECTED : STATE_IDLE_ADVERTISING;
        Serial.println(F("[AA] RFCOMM Channel 1 closed."));
    }

    // 1. Stage 1 Trigger: Send WifiStartRequest 300ms after RFCOMM opens
    if (isAaConnected && currentState == STATE_AA_CHANNEL_OPEN && (now - connectionStartTime >= 300)) {
        Serial.println(F("[AA] Initiating Stage 1: Transmitting WifiStartRequest to phone..."));
        sendWifiStart();
        currentState = STATE_SENT_START_REQUEST;
    }

    // 2. Proactively send WifiInfoResponse 500ms after WifiStartRequest
    if (isAaConnected && currentState == STATE_SENT_START_REQUEST && (now - connectionStartTime >= 800)) {
        Serial.println(F("[AA] Proactively transmitting WifiInfoResponse with Wi-Fi credentials..."));
        sendWifiInfo();
    }

    // 3. Read incoming RFCOMM bytes from phone
    if (isAaConnected && SerialBT.available()) {
        std::vector<uint8_t> incoming;
        while (SerialBT.available()) {
            incoming.push_back((uint8_t)SerialBT.read());
            delayMicroseconds(200);
        }
        if (!incoming.empty()) {
            handleIncomingPacket(incoming.data(), incoming.size());
        }
    }

    // 4. Retry safeguard after 4s if completion status hasn't arrived yet
    if (isAaConnected && currentState == STATE_SENT_INFO_RESPONSE && lastInfoSentTime != 0 && (now - lastInfoSentTime >= 4000)) {
        Serial.println(F("[AA] Retry guard: Re-transmitting WifiInfoResponse..."));
        sendWifiInfo();
        lastInfoSentTime = 0;
    }

    // 5. Status LED:
    // - Idle Advertising: 1 Hz blink
    // - HFP Connected: 2 Hz blink
    // - AA Handshake: Fast blink
    // - Complete: Solid ON
    if (currentState == STATE_HANDSHAKE_COMPLETE) {
        digitalWrite(LED_BUILTIN, HIGH);
    } else {
        uint32_t interval = 1000;
        if (currentState == STATE_HFP_CONNECTED) interval = 500;
        else if (currentState >= STATE_AA_CHANNEL_OPEN) interval = 150;

        if (now - lastLedToggle >= interval) {
            lastLedToggle = now;
            ledState = !ledState;
            digitalWrite(LED_BUILTIN, ledState ? HIGH : LOW);
        }
    }

    delay(10);
}

void sendWifiStart() {
    std::vector<uint8_t> packet = buildWifiStartRequest(AA_HU_IP, AA_HU_PORT);
    SerialBT.write(packet.data(), packet.size());
    printHexBuffer("[>>] SENT WifiStartRequest", packet.data(), packet.size());
    Serial.printf("[AA] -> Advised Phone to connect to head unit at TCP %s:%d\n\n", AA_HU_IP, AA_HU_PORT);
}

void sendWifiInfo() {
    std::vector<uint8_t> packet = buildWifiInfoResponse(AA_WIFI_SSID, AA_WIFI_PASSPHRASE, AA_WIFI_BSSID);
    SerialBT.write(packet.data(), packet.size());
    printHexBuffer("[>>] SENT WifiInfoResponse", packet.data(), packet.size());
    Serial.println(F("[AA] -> Provided Wi-Fi credentials to phone:"));
    Serial.printf("        SSID: %s | BSSID: %s\n\n", AA_WIFI_SSID, AA_WIFI_BSSID);
    currentState = STATE_SENT_INFO_RESPONSE;
    lastInfoSentTime = millis();
}

void handleIncomingPacket(const uint8_t* data, size_t len) {
    if (len == 0) return;

    Serial.printf("[BT << RECV] Received %d bytes from phone:\n", (int)len);
    printHexBuffer("[BT << HEX]", data, len);

    if (len >= 4) {
        uint16_t msgLen = (data[0] << 8) | data[1];
        uint16_t msgId = (data[2] << 8) | data[3];
        Serial.printf("[AA << PARSER] Message ID: %u (Payload Len: %u bytes)\n", msgId, msgLen);

        switch (msgId) {
            case MSG_WIFI_INFO_REQUEST:
                Serial.println(F("[AA << RECV] -> MSG_WIFI_INFO_REQUEST from phone! Answering immediately..."));
                sendWifiInfo();
                break;

            case MSG_WIFI_START_RESPONSE:
                Serial.println(F("[AA << RECV] -> MSG_WIFI_START_RESPONSE: Phone accepted projection params!"));
                break;

            case MSG_WIFI_CONNECT_STATUS:
                Serial.println(F("[AA << RECV] -> MSG_WIFI_CONNECT_STATUS: Phone reports Wi-Fi connection result!"));
                currentState = STATE_HANDSHAKE_COMPLETE;
                Serial.println(F("\n*****************************************************************"));
                Serial.println(F(" *** ANDROID AUTO WIRELESS HANDSHAKE SUCCESSFULLY COMPLETED! ***"));
                Serial.println(F(" *** Phone is connecting to head unit Android Auto TCP server! ***"));
                Serial.println(F("*****************************************************************\n"));
                break;

            default:
                Serial.printf("[AA << RECV] -> Received Message ID: %u\n", msgId);
                break;
        }
    }
}

void printHexBuffer(const char* label, const uint8_t* buf, size_t len) {
    Serial.printf("%s (%d bytes): ", label, (int)len);
    for (size_t i = 0; i < len; i++) {
        Serial.printf("%02X ", buf[i]);
    }
    Serial.println();
}
