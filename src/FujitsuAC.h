#pragma once

//WiFi
#include <WiFi.h>

// Access point
#include <WebServer.h>
#include <LittleFS.h>
#include <NetworkClient.h>
#include <WiFiAP.h>
#include <DNSServer.h>

//OTA
#include <ESPmDNS.h>
#include <NetworkUdp.h>
#include <ArduinoOTA.h>

//MQTT
#include <PubSubClient.h>

#include <Config.h>
#include <Uart.h>
#include <IMqttBridge.h>

namespace FujitsuAC {

    class FujitsuAC {
    	public:
            FujitsuAC(
                uart_port_t uartPort,
                int rxPin,
                int txPin,
                int ledWPin,
                int ledRPin,
                int resetButtonPin
            );

			void setup();
	        void loop();

        private:
            Config _config;

            WebServer server;
            // Captive portal of the setup access point: every host name resolves to the device
            DNSServer dnsServer;

            WiFiClient espClient;
            PubSubClient _mqttClient;

            IMqttBridge* bridge = nullptr;

            uint32_t fallbackApCreatedAt = 0;
            bool webOtaAuthorized = false;
            bool littleFsReady = false;

            void saveConfig();

            void handleResetButton();

            bool isAPState();
            bool createAP();
            void setupOTA();
            void setupWebServer();

            void connectToWifi();
            void connectToMqtt();
            bool checkOtaWebAuth();
            bool checkWebAuth();
            String loadResource(const char *path);
            void sendResource(const char *path, const char *contentType);
            String profilesHtml() const;
            String jsonEscape(const String &value) const;
            String htmlEscape(const String &value) const;
            void handleRoot();
            void handleNotFound();
            void handleApiStatus();
            void handleAction();
            void handleConfigGet();
            void handleConfigPost();
            void handleRestart();
    };
}
