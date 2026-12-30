#pragma once

#include <NimBLEDevice.h>
#include "globals.h"
#include "TreadmillDevice.h"
#include "HasElapsed.h"
#include "OmniActivity.h"

/**
 * Simple helper to estimate miles-per-hour from the integer “speed” value.
 * In your original code, you used "0.00435 * value - 0.009".
 */
inline float convertToMPH(int value) {
    return (0.00435f * value) - 0.009f;
}

// ---------------------------------------------------------------------------
// TreadmillDeviceLifespanOmniConsole
// ---------------------------------------------------------------------------
class TreadmillDeviceLifespanOmniConsole : public TreadmillDevice {
  public:
    TreadmillDeviceLifespanOmniConsole() : connectionRetryTimer(5000) {} // ✅ Initialize here
    virtual ~TreadmillDeviceLifespanOmniConsole() {}

    /**
     * Called once from setup()
     */
    void setupHandler() override {
      // No setup needed for Bluetooth Low Energy.
      // Used by other implementations such as Retro Console which needs to configure Hardware Uarts
    }

    /**
     * Called repeatedly from main loop(),
     * You need to handle reconnecting as well as getting actual data from device.
     */
    void loopHandler() override {
      if (!consoleIsConnected) {
        connectionStateMachine();
      } else if (consoleWriteCharacteristic) {
        sendNextOpcodeIfAppropriate();
      }
    }

    bool isConnected() override {
      return consoleIsConnected;
    }

    bool isBle() override {
      return true;
    }

    String getBleServiceUuid() override {
      return CONSOLE_SERVICE_UUID;
    }

private:
    // -----------------------------------------------------------------------
    // Constants / OpCodes
    // -----------------------------------------------------------------------
    static constexpr const char* CONSOLE_NAME_PREFIX = "LifeSpan";
    static constexpr const char* CONSOLE_SERVICE_UUID   = "0000fff0-0000-1000-8000-00805f9b34fb";
    static constexpr const char* CONSOLE_CHAR_UUID_FFF1 = "0000fff1-0000-1000-8000-00805f9b34fb";
    static constexpr const char* CONSOLE_CHAR_UUID_FFF2 = "0000fff2-0000-1000-8000-00805f9b34fb";

    static constexpr uint8_t OPCODE_STEPS     = 0x88;
    static constexpr uint8_t OPCODE_DURATION  = 0x89;
    static constexpr uint8_t OPCODE_STATUS    = 0x91;
    static constexpr uint8_t OPCODE_DISTANCE  = 0x85;
    static constexpr uint8_t OPCODE_CALORIES  = 0x87;
    static constexpr uint8_t OPCODE_SPEED     = 0x82;

    // We'll request these opcodes in a round-robin fashion, we request STEPS and STATUS
    // more frequently so we're more responsive
    inline static constexpr uint8_t consoleCommandOrder[10] = {
        OPCODE_STEPS,    OPCODE_STATUS,   OPCODE_DURATION, OPCODE_STATUS,   OPCODE_DISTANCE,
        OPCODE_STEPS,    OPCODE_STATUS,   OPCODE_CALORIES, OPCODE_STATUS,   OPCODE_SPEED
    };
    static const int CONSOLE_COMMAND_COUNT = 10;

    // BLE scanning results
    NimBLEAddress foundConsoleAddress;
    bool foundConsole = false;

    // BLE client references for the console
    NimBLEClient* consoleClient = nullptr;
    NimBLERemoteCharacteristic* consoleNotifyCharacteristic = nullptr;
    NimBLERemoteCharacteristic* consoleWriteCharacteristic = nullptr;

    bool consoleIsConnected = false;
    int consoleCommandIndex = 0;
    unsigned long lastConsoleCommandSentAt = 0;
    const unsigned long consoleCommandUpdateIntervalMin = 300;   // minimal delay
    const unsigned long consoleCommandUpdateIntervalMax = 1400;  // fallback if no response

    uint8_t  lastConsoleCommandIndex = 0;
    uint8_t  lastConsoleCommandOpcode = 0;
    bool     commandResponseReceived = true;
    uint8_t  neverRecvCIDCount = 0;
    uint8_t  timesSessionStatusHasBeenTheSame = 0;
    int8_t   lastSessionStatus = -1;

private:
    // We'll store a single global pointer (singleton approach), so we can
    // reference 'this' inside the static callback:
    static TreadmillDeviceLifespanOmniConsole* globalInstance;
    HasElapsed connectionRetryTimer;

    // -----------------------------------------------------------------------
    // Connection Step 0: Orchestrates everything.
    // 1. Starts Scans
    // 2. If found, we connect
    // -----------------------------------------------------------------------
    void connectionStateMachine() {
      if (connectionRetryTimer.isIntervalUp()) {
        if (!foundConsole) {
          startScanForBLEPeripherals();
        }
        else {
          // Only connect if scanning has completely stopped (probably not needed)
          if (!NimBLEDevice::getScan()->isScanning()) {
            Debug.printf("Scan complete, attempting to connect...\n");
            connectToFoundConsole();
          } else {
            Debug.println("Waiting for scan to finish...");
          }
        }
      }
    }

    // -----------------------------------------------------------------------
    // Connection Step 1: Start a Scan, set callbacks for found devices
    // -----------------------------------------------------------------------
    void startScanForBLEPeripherals() {
      Debug.printf("Scanning for LifeSpan Omni Console...\n");
      foundConsole = false;
      auto* scan = NimBLEDevice::getScan();
      // Some Omni consoles put the LifeSpan name only in the scan response.
      scan->setActiveScan(true);
      scan->setScanCallbacks(&mScanCallbacks, false);
      scan->start(3000, false, true);
    }

    // -----------------------------------------------------------------------
    // Connection Step 2:
    // For each device found, see if it matches by device name
    // If found, set foundConsole and foundConsoleAddress.
    // -----------------------------------------------------------------------
    class InternalScanCallbacks : public NimBLEScanCallbacks {
      public:
        InternalScanCallbacks(TreadmillDeviceLifespanOmniConsole* parent) : mParent(parent) {}
        void onResult(const NimBLEAdvertisedDevice* advertisedDevice) override {
          if (VERBOSE_LOGGING) {
              Debug.printf("Advertised Device: %s\n",
                  advertisedDevice->toString().c_str());
          }
          if (advertisedDevice->haveName()) {
              std::string devName = advertisedDevice->getName();
              if (devName.rfind(CONSOLE_NAME_PREFIX, 0) == 0) {
                  Debug.printf("Found '%s' at %s (scan response: %u bytes)\n",
                      devName.c_str(), advertisedDevice->getAddress().toString().c_str(),
                      static_cast<unsigned>(advertisedDevice->getPayload().size() - advertisedDevice->getAdvLength()));
                  // Mark found so we can connect
                  NimBLEDevice::getScan()->stop();
                  mParent->foundConsoleAddress = advertisedDevice->getAddress();
                  mParent->foundConsole = true;

                  // IMPORTANT: I do not know why... but trying to connect immediately while the scan
                  // is happening does not work.  Causes all kinds of issues such as onScanEnd never being triggered.
                  // unhandled exceptions, etc.  I even tried delay(100);
                  // mParent->connectToFoundConsole();
                  mParent->connectionRetryTimer.runNextTimeIn(100); // not required, makes it try to connect quicker than 5s.
              }
          }
        }
        void onScanEnd(const NimBLEScanResults& results, int reason) override {
          Debug.printf("BLE Scan Ended, reason: %d, devices seen: %d\n", reason, results.getCount());
        }
    private:
        TreadmillDeviceLifespanOmniConsole* mParent;
    } mScanCallbacks{this};

    // -----------------------------------------------------------------------
    // Connection Step 3:
    // Now that we've found the device, we connect and subscribe to notifications
    // We setup some callbacks, onConsoleNotify that is called if subscribe success
    // -----------------------------------------------------------------------
    void connectToFoundConsole() {
      foundConsole = false; consoleIsConnected = false; //mark them as fails, gets fixed if makes till end.
      consoleWriteCharacteristic = nullptr;
      consoleNotifyCharacteristic = nullptr;
      if (!consoleClient) {
        consoleClient = NimBLEDevice::createClient();
        if (!consoleClient) {
          Debug.println("No BLE client available for Omni console.");
          return;
        }
        consoleClient->setClientCallbacks(&mClientCallbacks, false);
      }

      Debug.printf("Attempting to connect to: %s\n", foundConsoleAddress.toString().c_str());
      if (!consoleClient->connect(foundConsoleAddress)) {
        Debug.printf("Failed to connect to LifeSpan console.\n");
        return;
      }

      Debug.printf("Connected to Omni Console. Discovering services..\n");
      NimBLERemoteService* service = consoleClient->getService(CONSOLE_SERVICE_UUID);
      if (!service) {
        Debug.printf("Failed to find FFF0 service. Disconnecting...\n");
        consoleClient->disconnect();
        return;
      }

      // FFF1 = notify
      consoleNotifyCharacteristic = service->getCharacteristic(CONSOLE_CHAR_UUID_FFF1);
      if (!consoleNotifyCharacteristic) {
        Debug.println("Failed to find FFF1 char. Disconnecting...");
        consoleClient->disconnect();
        return;
      }
      // We attach ourselves as a global instance for the callback
      globalInstance = this;

      auto* write = service->getCharacteristic(CONSOLE_CHAR_UUID_FFF2);
      if (!write || (!write->canWrite() && !write->canWriteNoResponse())) {
        Debug.println("FFF2 characteristic not found or not writable.");
        consoleClient->disconnect();
        return;
      }

      // TR1200Pro streams activity on FFF1. Only older consoles need A1 queries.
      consoleWriteCharacteristic = write->canWrite() ? write : nullptr;
      if (!consoleNotifyCharacteristic->canNotify() ||
          !consoleNotifyCharacteristic->subscribe(true, onConsoleNotify)) {
        Debug.println("Failed to subscribe to FFF1.");
        consoleClient->disconnect();
        return;
      }
      Debug.println(consoleWriteCharacteristic ? "Omni: polling FFF2" : "Omni: listening on FFF1");

      consoleIsConnected = true;
      foundConsole = true;
    }

    // -----------------------------------------------------------------------
    // Connection Step 4:
    // Upon successful characteristic subscription, we set mParent->consoleIsConnected
    // We also setup callbacks in case we get disconnected.
    // -----------------------------------------------------------------------
    class InternalClientCallback : public NimBLEClientCallbacks {
      public:
        InternalClientCallback(TreadmillDeviceLifespanOmniConsole* parent) : mParent(parent) {}
        void onConnect(NimBLEClient* pclient) override {
            Debug.printf("Console client connected.\n");
            // Wait for service discovery and subscription before polling.
        }
        void onDisconnect(NimBLEClient* pclient, int reason) override {
            Debug.printf("!!! Console client disconnected.\n");
            mParent->consoleIsConnected = false;
            mParent->consoleWriteCharacteristic = nullptr;
        }
      private:
        TreadmillDeviceLifespanOmniConsole* mParent;
    } mClientCallbacks{this};


    // -----------------------------------------------------------------------
    // GETTING STEP DATA FROM THE TREADMILL
    // -----------------------------------------------------------------------
    //
    // To get data from the Omni Console. You follow this procedure.
    // 1. Subscribe to the notification characteristic (FFF1) (see: connectToFoundConsole)
    // 2. Write a command payload to the WRITE Characteristic (FFF2). (see: requestDataFromOmniConsole)
    // 3. Receive data on the notification callback (see: onConsoleNotify)
    // -----------------------------------------------------------------------

  void sendNextOpcodeIfAppropriate() {
      uint32_t millisSinceLast = millis() - lastConsoleCommandSentAt;
      bool canSend = (commandResponseReceived && (millisSinceLast >= consoleCommandUpdateIntervalMin));
      bool forcedSend = (millisSinceLast >= consoleCommandUpdateIntervalMax);

      if (canSend || forcedSend) {
        lastConsoleCommandSentAt = millis();

        if (!consoleWriteCharacteristic) {
          Debug.println("WARN: Tried to send opcode, but write characteristic is null.");
          return;
        }

        uint8_t opcode = consoleCommandOrder[consoleCommandIndex];
        uint8_t consoleCmdBuf[6] = { 0xA1, opcode, 0x00, 0x00, 0x00, 0x00 };

        if (!commandResponseReceived) {
            Debug.printf("ERROR: No response from opcode 0x%02X\n", lastConsoleCommandOpcode);
            neverRecvCIDCount++;
        }

        Debug.printf("Sending opcode 0x%02X (idx=%d)\n", opcode, consoleCommandIndex);
        consoleWriteCharacteristic->writeValue((const uint8_t*)consoleCmdBuf, sizeof(consoleCmdBuf));

        lastConsoleCommandIndex  = consoleCommandIndex;
        lastConsoleCommandOpcode = opcode;
        commandResponseReceived  = false;
        consoleCommandIndex = (consoleCommandIndex + 1) % CONSOLE_COMMAND_COUNT;
      }
    }

    static void onConsoleNotify(
        NimBLERemoteCharacteristic* pCharacteristic,
        uint8_t* data, size_t length, bool isNotify)
    {
        if (!globalInstance) {
            return;
        }
        globalInstance->handleConsoleNotification(data, length); // allow us to get access to class variables.
    }

    OmniActivity activity;

    void handleStream(const uint8_t* data, size_t length) {
      const auto event = activity.receive(data, length);
      if (event == OmniActivity::Event::Ignore) return;

      if (event == OmniActivity::Event::Start) {
        gSteps = 0;
        sessionStartedDetected();
      }
      if (gSteps != activity.sessionSteps()) {
        gSteps = activity.sessionSteps();
        Debug.printf("Steps: %u\n", gSteps);
      }
      if (event == OmniActivity::Event::End) {
        if (gSteps) sessionEndedDetected();
        else gIsTreadmillActive = false;
      }
    }

    void handleConsoleNotification(uint8_t* data, size_t length) {
      if (VERBOSE_LOGGING) {
          Debug.printf("RESP %02X: ", lastConsoleCommandIndex);
          for (size_t i = 0; i < length; i++) {
              Debug.printf_noTs("%02X ", data[i]);
          }
          Debug.println("");
      }

      if (!consoleWriteCharacteristic) {
        handleStream(data, length);
        return;
      }
      if (length < 5) return;

      // Parse the response
      switch (lastConsoleCommandOpcode) {
        case OPCODE_STEPS:
          gSteps = data[2] * 256 + data[3];
          Debug.printf("Steps: %d\n", gSteps);
          break;

        case OPCODE_CALORIES:
          gCalories = data[2] * 256 + data[3];
          Debug.printf("Calories: %d\n", gCalories);
          break;

        case OPCODE_DISTANCE:
          gDistance = data[2] * 256 + data[3];
          // TODO finish, set to same unit as FTMS
          // Debug.printf("Distance: %d\n", distance);
          break;

        case OPCODE_SPEED: {
          int avgSpeedInt = data[2] * 256 + data[3];
          float avgSpeedFloat = convertToMPH(avgSpeedInt);
          Debug.printf("Avg Speed: %d => %.1f MPH\n", avgSpeedInt, avgSpeedFloat);
          break;
        }
        case OPCODE_DURATION:
          Debug.printf("DURATION: %d:%d:%d\n", data[2], data[3], data[4]);
          if (wasTimeSet) {
            // Fixes issue where device powers on after a session on treadmill had started (or if time wasn't set when session started)
            uint32_t sessionStartTime = (uint32_t)time(nullptr) - ((data[4]) + (data[3] * 60) + (data[2] * 60 * 60));
            gCurrentSession.start = sessionStartTime;
          }
          break;

        case OPCODE_STATUS: {
          uint8_t status = data[2];
          if (data[3] || data[4]) {
            // Possibly an invalid status response
            commandResponseReceived = true;
            return;
          }
          // See your original code:
          #define STATUS_RUNNING 3
          #define STATUS_PAUSED 5
          #define STATUS_SUMMARY_SCREEN 4
          #define STATUS_STANDBY 1

          // In order to improve reliability of session start/stop detection, we ensure we get the same value
          // at least twice.  It's not uncommon to miss command or get the wrong response.  I found without this
          // we were detecting sessions ending early resulting in lots of duplicate overlapping sessions.
          if (lastSessionStatus == status) {
            timesSessionStatusHasBeenTheSame++;
          } else {
            timesSessionStatusHasBeenTheSame = 0;
          }
          lastSessionStatus = status;

          switch (status) {
            case STATUS_RUNNING:
              Debug.println("Treadmill: RUNNING");
              if (!gIsTreadmillActive && timesSessionStatusHasBeenTheSame >= 1) {
                  sessionStartedDetected();
              }
              break;
            case STATUS_PAUSED:
            case STATUS_SUMMARY_SCREEN:
            case STATUS_STANDBY:
              Debug.printf("Treadmill: %s\n",
                  (status==STATUS_PAUSED ? "PAUSED" :
                  (status==STATUS_SUMMARY_SCREEN ? "SUMMARY_SCREEN" : "STANDBY")));
              if (gIsTreadmillActive && timesSessionStatusHasBeenTheSame >= 1) {
                  sessionEndedDetected();
              }
              break;
            default:
              Debug.printf("Unknown status: %d\n", status);
          }
          break;
      }
      default:
          break;
      }
      commandResponseReceived = true;
    }

    void requestDataFromOmniConsole() {

      // Most commands come back in 300ms, but sometimes it just randomly takes longer.
      // Rather then solving for the slowest case which, I try more often.
      // If we get to the max interval, then we assume the command got lost in transit.
      static HasElapsed minUpdateInterval(consoleCommandUpdateIntervalMin);
      static HasElapsed maxUpdateInterval(consoleCommandUpdateIntervalMax);

      uint32_t millisSinceLast = millis() - lastConsoleCommandSentAt;
      bool canSend = (commandResponseReceived && minUpdateInterval.isIntervalUp());
      bool forcedSend = maxUpdateInterval.isIntervalUp();

      if (canSend || forcedSend) {
        lastConsoleCommandSentAt = millis();

        uint8_t opcode = consoleCommandOrder[consoleCommandIndex];
        uint8_t consoleCmdBuf[6] = { 0xA1, opcode, 0x00, 0x00, 0x00, 0x00 };

        if (!commandResponseReceived) {
          Debug.printf("ERROR: No response from opcode 0x%02X\n", lastConsoleCommandOpcode);
          neverRecvCIDCount++;
        }

        Debug.printf("Sending opcode 0x%02X (idx=%d)\n", opcode, consoleCommandIndex);
        consoleWriteCharacteristic->writeValue((const uint8_t*)consoleCmdBuf, sizeof(consoleCmdBuf));

        lastConsoleCommandIndex  = consoleCommandIndex;
        lastConsoleCommandOpcode = opcode;
        commandResponseReceived  = false;

        consoleCommandIndex = (consoleCommandIndex + 1) % CONSOLE_COMMAND_COUNT;
      }
    }
};

// Initialize the static pointer to null
TreadmillDeviceLifespanOmniConsole* TreadmillDeviceLifespanOmniConsole::globalInstance = nullptr;
