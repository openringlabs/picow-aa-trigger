# `picow-aa-trigger`

Generic **Wireless Android Auto Bluetooth trigger** firmware for the **Raspberry Pi Pico W** (`RP2040` + **Infineon CYW43439**).

It emulates an automotive Bluetooth Classic head unit (`HFP` + Android Auto Wireless RFCOMM trigger) so any Android Auto phone automatically joins a Wi-Fi AP and opens the Android Auto TCP socket on your head unit, **OpenAuto / Crankshaft / Headunit Reloaded** setup, Raspberry Pi receiver, or embedded car display whose built-in Bluetooth Classic is missing or broken.

---

## 1. How It Works

```mermaid
flowchart LR
    Phone["Android Phone"] <-->|"Bluetooth Classic (HFP Ch 2 + AA RFCOMM Ch 1)"| Pico["Raspberry Pi Pico W (CYW43439 + BTstack)"]
    Pico -->|"WifiStartRequest (AA_HU_IP : AA_HU_PORT)"| Phone
    Pico -->|"WifiInfoResponse (SSID / PSK / BSSID)"| Phone
    Phone <-->|"Wi-Fi Direct / AP TCP Socket"| HU["Android Auto Head Unit (OpenAuto / HUR / OEM HU)"]
```

Unlike BLE-only microcontrollers (such as ESP32-C3), the **Raspberry Pi Pico W** features the **Infineon CYW43439** wireless chip with **Bluetooth Classic (BR/EDR)** support via Earle Philhower's `arduino-pico` core and BlueKitchen **BTstack**:

* **Hands-Free Profile (RFCOMM Ch 2):** Registers HFP Hands-Free (`0x111E`) and completes the AT SLC handshake (`AT+BRSF`, `AT+CIND`, `AT+CMER`) so Android recognizes the trigger as `"Connected for calls"` and launches Android Auto Wireless.
* **Android Auto Wireless SDP (RFCOMM Ch 1):** Advertises the standard 128-bit Android Auto Wireless UUID (`4de17a00-52cb-11e6-bdf4-0800200c9a66`) alongside Class of Device `0x6C0420`.
* **Auto-Pairing:** Supports Secure Simple Pairing (`Just Works`) and legacy PIN `0000`.
* **Wi-Fi Handoff Protocol:** Sends protobuf-framed `WifiStartRequest` (`AA_HU_IP:AA_HU_PORT`) and `WifiInfoResponse` (`AA_WIFI_SSID`, `AA_WIFI_PASSPHRASE`, `AA_WIFI_BSSID`) over RFCOMM Channel 1 so Android Auto joins your head unit's Wi-Fi network and connects to its listening TCP port.

> [!NOTE]
> This firmware handles the **Bluetooth Wireless Android Auto bootstrap trigger** only; it does not bridge HFP SCO voice audio over USB/I2S.

---

## 2. Configure Your Head Unit Credentials

Copy [include/config.example.h](include/config.example.h) to `include/config.h` *(gitignored)* and set the Wi-Fi AP and TCP server details of your Android Auto receiver:

```cpp
#define AA_BT_DEVICE_NAME    "WirelessAA-Trigger"
#define AA_WIFI_SSID         "YOUR_HU_WIFI_SSID"
#define AA_WIFI_PASSPHRASE   "YOUR_HU_WIFI_PSK"
#define AA_WIFI_BSSID        "AA:BB:CC:DD:EE:FF" // Head unit Wi-Fi AP / P2P BSSID
#define AA_HU_IP             "192.168.4.1"       // Head unit TCP server IP (e.g. 192.168.4.1, 172.16.222.97)
#define AA_HU_PORT           5277                // Head unit AA listening TCP port (e.g. 5277, 7612)
```

If `include/config.h` is omitted, defaults fall back to placeholders in [include/aa_protocol.h](include/aa_protocol.h).

---

## 3. Build & Flash (PlatformIO)

1. Open this folder in VS Code with **PlatformIO** (`platformio.ini`).
2. Hold **BOOTSEL** on the Pico W while plugging it in via USB (needed on first flash).
3. Build, upload, and monitor serial logs at `115200` baud:
   ```sh
   pio run
   pio run -t upload
   pio device monitor -b 115200
   ```

---

## 4. Pairing & Onboard LED Status

1. Power the Pico W from any 5 V USB port near your head unit.
2. Enable Bluetooth and Wi-Fi on your Android phone, scan for `AA_BT_DEVICE_NAME`, and pair.
3. **Onboard green LED status:**
   * **Slow blink (1 Hz):** Idle advertising, waiting for phone
   * **Medium blink (2 Hz):** HFP connected, awaiting AA RFCOMM Channel 1
   * **Fast blink (~6–7 Hz):** RFCOMM Wi-Fi credential handshake in progress
   * **Solid ON:** `MSG_WIFI_CONNECT_STATUS` received — Wireless Android Auto active

---

## 5. Related Projects & License
* **[openringlabs/mgu-bt-bridge](https://github.com/openringlabs/mgu-bt-bridge)** — Full userspace Linux USB Bluetooth Classic bridge in Go (`usbfs`) with full-duplex HFP SCO call audio & steering-wheel integration for BMW MGU iDrive 7.
* **License:** [MIT](LICENSE)
