/*
  FujitsuAC - ESP32 libary for controlling FujitsuAC through MQTT
  Copyright (c) 2025 Benas Ragauskas. All rights reserved.
  
  Project home: https://github.com/Benas09/FujitsuAC
*/

#pragma once

#include "TFSXW1Bridge.h"

namespace FujitsuAC {
    TFSXW1Bridge::TFSXW1Bridge(
        Config &config,
        PubSubClient &mqttClient
    ):
        IMqttBridge(
            config,
            mqttClient
        )
    {}

    void TFSXW1Bridge::loop() {
        IMqttBridge::loop();

        if (IMqttBridge::UartStatus::Initialized != _uartStatus) {
            this->initializeUart();

            return;
        }

        _controller->loop();

        const uint32_t now = millis();
        this->updateEnergyEstimate(now);

        if (!this->isPoweringOn) {
            return;
        }

        if (_controller->isPoweredOn()) {
            this->stopPowerOnRetry();

            return;
        }

        if ((now - this->powerOnRetryStartedMillis) >= this->powerOnRetryTimeoutMillis) {
            this->stopPowerOnRetry();
            this->debug("warning", "Power-on retry timeout");

            return;
        }

        _controller->setPower(TFSXW1Enums::Power::On);
    }

    void TFSXW1Bridge::initializeController() {
        this->debug("info", "TFSXW1: Initialize controller");

        _controller = new TFSXW1Controller(*_uart);

        _prefs.begin("fujitsu_energy", false);
        // "total-kwh" is the float counter written by previous versions
        _energyKwh = _prefs.isKey("total-kwh-d")
            ? _prefs.getDouble("total-kwh-d", 0.0)
            : _prefs.getFloat("total-kwh", 0.0f);
        _prefs.end();

        _powerWatts = _config.getStandbyPower();
        _lastUpdate = millis();
        _lastSave = _lastUpdate;

        this->registerBaseEntities();
        this->registerSwitch(TFSXW1Controller::Address::Power);

        _controller->setOnRegisterChangeCallback([this](const RegistryTable::Register* reg) {
            this->onRegisterChange(reg);
        });

        _controller->setDebugCallback([this](const char* name, const char* message) {
            this->debug(name, message);
        });

        _controller->setup();

        this->registerClimateEntity();

        //Send initial registry values after Controller initialization
        size_t registryCount;
        const RegistryTable::Register* registers = _controller->getAllRegisters(registryCount);

        for (size_t i = 0; i < registryCount; ++i) {
            if (
                registers[i].address == TFSXW1Controller::Address::ActualTemp
                || registers[i].address == TFSXW1Controller::Address::OutdoorTemp
                || registers[i].address == TFSXW1Controller::Address::SetpointTemp
            ) {
                continue;
            }

            this->onRegisterChange(&registers[i]);
        }

        this->debug("info", "TFSXW1: Controller initialized");
    }

    void TFSXW1Bridge::startPowerOnRetry() {
        this->isPoweringOn = true;
        this->powerOnRetryStartedMillis = millis();

        this->debug("info", "Power-on pending");
    }

    void TFSXW1Bridge::stopPowerOnRetry() {
        this->isPoweringOn = false;
        this->powerOnRetryStartedMillis = 0;
    }

    void TFSXW1Bridge::registerClimateEntity() {
        String deviceName = _config.getDeviceName();
        deviceName.toLowerCase();
        String p = "{";
        p += "\"name\": \"climate\",";
        p += "\"unique_id\": \"" + _config.getUniqueId() + "/climate\",";
        p += "\"default_entity_id\":\"climate." + deviceName + "_climate\",";
        p += "\"icon\": \"mdi:air-conditioner\",";

        p += "\"availability_topic\": \"fujitsu/" + _config.getUniqueId() + "/status\",";
        p += "\"payload_available\": \"online\",";
        p += "\"payload_not_available\": \"offline\",";

        p += "\"mode_command_topic\": \"fujitsu/" + _config.getUniqueId() + "/set/mode\",";
        p += "\"mode_state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/mode\",";
        p += "\"action_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/action\",";

        p += "\"temperature_command_topic\": \"fujitsu/" + _config.getUniqueId() + "/set/temp\",";
        p += "\"temperature_state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/temp\",";

        p += "\"fan_mode_command_topic\": \"fujitsu/" + _config.getUniqueId() + "/set/fan\",";
        p += "\"fan_mode_state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/fan\",";

        p += "\"current_temperature_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/actual_temp\",";
        p += "\"current_humidity_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/humidity\",";

        p += "\"min_temp\": 16,";
        p += "\"max_temp\": 30,";
        p += "\"temp_step\": 0.5,";
        p += "\"temperature_unit\": \"C\",";
        p += "\"modes\": [\"off\", \"auto\", \"cool\", \"dry\", \"fan_only\", \"heat\"],";
        p += "\"fan_modes\": [\"auto\", \"quiet\", \"low\", \"medium\", \"high\"],";

        if (_controller->isFeatureSupported(TFSXW1Controller::Address::VerticalSwingSupported)) {
            p += "\"swing_modes\": [\"on\", \"off\"],";
            p += "\"swing_mode_state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/vertical_swing\",";
            p += "\"swing_mode_command_topic\": \"fujitsu/" + _config.getUniqueId() + "/set/vertical_swing\",";
        }

        if (_controller->isFeatureSupported(TFSXW1Controller::Address::HorizontalSwingSupported)) {
            p += "\"swing_horizontal_modes\": [\"on\", \"off\"],";
            p += "\"swing_horizontal_mode_state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/horizontal_swing\",";
            p += "\"swing_horizontal_mode_command_topic\": \"fujitsu/" + _config.getUniqueId() + "/set/horizontal_swing\",";
        }

        bool first = true;

        p += "\"preset_modes\": [";

        if (_controller->isFeatureSupported(TFSXW1Controller::Address::PowerfulSupported)) {
            if (!first) p += ", ";
            first = false;

            p += "\"boost\"";
        }

        if (_controller->isFeatureSupported(TFSXW1Controller::Address::EconomyModeSupported)) {
            if (!first) p += ", ";
            first = false;

            p += "\"eco\"";
        }

        p += "],";

        p += "\"preset_mode_state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/preset\",";
        p += "\"preset_mode_command_topic\": \"fujitsu/" + _config.getUniqueId() + "/set/preset\",";
        

        p += this->deviceConfig;
        p += "}";

        char topic[128];
        snprintf(topic, sizeof(topic), "homeassistant/climate/%s/climate/config", _config.getUniqueId().c_str());
        this->mqttClient.publish(topic, p.c_str(), true);
    }

    void TFSXW1Bridge::registerBaseEntities() {
        char topic[128];
        String deviceName = _config.getDeviceName();
        deviceName.toLowerCase();
        String p = "{";
        p += "\"name\": \"actual_temp\",";
        p += "\"availability_topic\": \"fujitsu/" + _config.getUniqueId() + "/status\",";
        p += "\"payload_available\": \"online\",";
        p += "\"payload_not_available\": \"offline\",";
        p += "\"state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/actual_temp\",";
        p += "\"unit_of_measurement\": \"°C\",";
        p += "\"unique_id\": \"" + _config.getUniqueId() + "_actual_temp\",";
        p += "\"default_entity_id\":\"sensor." + deviceName + "_actual_temp\",";
        p += "\"device_class\": \"temperature\",";
        p += this->deviceConfig;
        p += "}";

        snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/actual_temp/config", _config.getUniqueId().c_str());
        this->mqttClient.publish(topic, p.c_str(), true);

        p = "{";
        p += "\"name\": \"outdoor_temp\",";
        p += "\"availability_topic\": \"fujitsu/" + _config.getUniqueId() + "/status\",";
        p += "\"payload_available\": \"online\",";
        p += "\"payload_not_available\": \"offline\",";
        p += "\"state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/outdoor_temp\",";
        p += "\"unit_of_measurement\": \"°C\",";
        p += "\"unique_id\": \"" + _config.getUniqueId() + "_outdoor_temp\",";
        p += "\"default_entity_id\":\"sensor." + deviceName + "_outdoor_temp\",";
        p += "\"device_class\": \"temperature\",";
        p += this->deviceConfig;
        p += "}";

        snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/outdoor_temp/config", _config.getUniqueId().c_str());
        this->mqttClient.publish(topic, p.c_str(), true);
        p = "{";
        p += "\"name\":\"AC Estimated Power\",";
        // "state/power" belongs to the on/off switch, so the estimate needs its own topic
        p += "\"state_topic\":\"fujitsu/" + _config.getUniqueId() + "/state/estimated_power\",";
        p += "\"availability_topic\":\"fujitsu/" + _config.getUniqueId() + "/status\",";
        p += "\"payload_available\":\"online\",";
        p += "\"payload_not_available\":\"offline\",";
        p += "\"unit_of_measurement\":\"W\",";
        p += "\"device_class\":\"power\",";
        p += "\"state_class\":\"measurement\",";
        p += "\"unique_id\":\"" + _config.getUniqueId() + "_fujitsu_power\",";
        p += "\"default_entity_id\":\"sensor." + deviceName + "_fujitsu_power\",";
        p += this->deviceConfig;
        p += "}";
        snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/power/config", _config.getUniqueId().c_str());
        mqttClient.publish(topic, p.c_str(), true);

        p = "{";
        p += "\"name\":\"AC Estimated Energy\",";
        p += "\"state_topic\":\"fujitsu/" + _config.getUniqueId() + "/state/energy\",";
        p += "\"availability_topic\":\"fujitsu/" + _config.getUniqueId() + "/status\",";
        p += "\"payload_available\":\"online\",";
        p += "\"payload_not_available\":\"offline\",";
        p += "\"unit_of_measurement\":\"kWh\",";
        p += "\"device_class\":\"energy\",";
        p += "\"state_class\":\"total_increasing\",";
        p += "\"unique_id\":\"" + _config.getUniqueId() + "_fujitsu_energy\",";
        p += "\"default_entity_id\":\"sensor." + deviceName + "_fujisu_energy\",";
        p += this->deviceConfig;
        p += "}";
        snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/energy/config", _config.getUniqueId().c_str());
        mqttClient.publish(topic, p.c_str(), true);

        p = "{";
        p += "\"name\": \"defrosting\",";
        p += "\"availability_topic\": \"fujitsu/" + _config.getUniqueId() + "/status\",";
        p += "\"payload_available\": \"online\",";
        p += "\"payload_not_available\": \"offline\",";
        p += "\"state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/defrosting\",";
        p += "\"payload_on\": \"on\",";
        p += "\"payload_off\": \"off\",";
        p += "\"unique_id\": \"" + _config.getUniqueId() + "_defrosting\",";
        p += "\"device_class\": \"running\",";
        p += "\"icon\": \"mdi:snowflake-melt\",";
        p += this->deviceConfig;
        p += "}";

        snprintf(topic, sizeof(topic), "homeassistant/binary_sensor/%s_defrosting/config", _config.getUniqueId().c_str());
        this->mqttClient.publish(topic, p.c_str(), true);

        this->debug("info", "Base entities registered");
    }

    void TFSXW1Bridge::registerSwitch(TFSXW1Controller::Address address) {
        String propertyName = String(this->addressToString(address));
        
        String p = "{";
        String deviceName = _config.getDeviceName();
        deviceName.toLowerCase();
        p += "\"name\": \"" + propertyName + "\",";
        p += "\"unique_id\": \"" + _config.getUniqueId() + "_" + propertyName + "\",";
        p += "\"default_entity_id\":\"switch." + deviceName + "_" + propertyName + "\",";
        p += "\"availability_topic\": \"fujitsu/" + _config.getUniqueId() + "/status\",";
        p += "\"payload_available\": \"online\",";
        p += "\"payload_not_available\": \"offline\",";
        p += "\"state_topic\": \"fujitsu/" + _config.getUniqueId() + "/state/" + propertyName + "\",";
        p += "\"command_topic\": \"fujitsu/" + _config.getUniqueId() + "/set/" + propertyName + "\",";

        if (
            TFSXW1Controller::Address::VerticalAirflow == address
            || TFSXW1Controller::Address::HorizontalAirflow == address
        ) {
            int count = TFSXW1Controller::Address::VerticalAirflow == address
                ? _controller->getVerticalAirflowDirectionCount()
                : _controller->getHorizontalAirflowDirectionCount()
            ;

            count = count > 6 ? 6 : count;

            p += "\"options\": [";

            for (int i = 1; i <= count; i++) {
                p += '"';
                p += char('0' + i);
                p += '"';

                if (i < count) {
                    p += ",";
                }
            }

            p += "],";
        } else {
            p += "\"payload_on\": \"on\",";
            p += "\"payload_off\": \"off\",";
        }
        
        p += this->deviceConfig;
        p += "}";

        char topic[128];

        if (
            TFSXW1Controller::Address::VerticalAirflow == address
            || TFSXW1Controller::Address::HorizontalAirflow == address
        ) {
            snprintf(topic, sizeof(topic), "homeassistant/select/%s/%s/config", _config.getUniqueId().c_str(), propertyName.c_str());
        } else {
            snprintf(topic, sizeof(topic), "homeassistant/switch/%s/%s/config", _config.getUniqueId().c_str(), propertyName.c_str());
        }

        this->mqttClient.publish(topic, p.c_str(), true);

        char message[64];
        snprintf(message, sizeof(message), "Switch '%s' registered", propertyName.c_str());

        this->debug("info", message);
    }

    void TFSXW1Bridge::handleMqttCommand(const char *property, const char* payload) {
        if (nullptr == _controller) {
            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::Power))) {
            TFSXW1Enums::Power power = this->stringToEnum(TFSXW1Enums::Power::Off, payload);

            if (power == TFSXW1Enums::Power::Off) {
                this->stopPowerOnRetry();
            } else if (!_controller->isPoweredOn()) {
                this->startPowerOnRetry();
            }

            _controller->setPower(power);

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::MinimumHeat))) {
            _controller->setMinimumHeat(this->stringToEnum(TFSXW1Enums::MinimumHeat::Off, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::Mode))) {
            if (0 == strcmp(payload, "off")) {
                this->stopPowerOnRetry();
                _controller->setPower(TFSXW1Enums::Power::Off);

                return;
            }

            _controller->setMode(this->stringToEnum(TFSXW1Enums::Mode::Auto, payload));

            if (!_controller->isPoweredOn()) {
                this->startPowerOnRetry();
            }

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::SetpointTemp))) {
            _controller->setTemp(payload);

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::FanSpeed))) {
            _controller->setFanSpeed(this->stringToEnum(TFSXW1Enums::FanSpeed::Auto, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::VerticalAirflow))) {
            _controller->setVerticalAirflow(this->stringToEnum(TFSXW1Enums::VerticalAirflow::Position1, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::VerticalSwing))) {
            _controller->setVerticalSwing(this->stringToEnum(TFSXW1Enums::VerticalSwing::Off, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::HorizontalAirflow))) {
            _controller->setHorizontalAirflow(this->stringToEnum(TFSXW1Enums::HorizontalAirflow::Position1, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::HorizontalSwing))) {
            _controller->setHorizontalSwing(this->stringToEnum(TFSXW1Enums::HorizontalSwing::Off, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::Powerful))) {
            _controller->setPowerful(this->stringToEnum(TFSXW1Enums::Powerful::Off, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::EconomyMode))) {
            _controller->setEconomy(this->stringToEnum(TFSXW1Enums::EconomyMode::Off, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::EnergySavingFan))) {
            _controller->setEnergySavingFan(this->stringToEnum(TFSXW1Enums::EnergySavingFan::Off, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::OutdoorUnitLowNoise))) {
            _controller->setOutdoorUnitLowNoise(this->stringToEnum(TFSXW1Enums::OutdoorUnitLowNoise::Off, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::HumanSensor))) {
            _controller->setHumanSensor(this->stringToEnum(TFSXW1Enums::HumanSensor::Off, payload));

            return;
        }

        if (0 == strcmp(property, this->addressToString(TFSXW1Controller::Address::CoilDry))) {
            _controller->setCoilDry(this->stringToEnum(TFSXW1Enums::CoilDry::Off, payload));

            return;
        }

        if (0 == strcmp(property, "preset")) {
            if (0 == strcmp(payload, "boost")) {
                _controller->setPowerful(TFSXW1Enums::Powerful::On);
            } else if (0 == strcmp(payload, "eco")) {
                _controller->setEconomy(TFSXW1Enums::EconomyMode::On);
            } else {
                if (_controller->isPowerfulEnabled()) {
                    _controller->setPowerful(TFSXW1Enums::Powerful::Off);
                } else if (_controller->isEconomyEnabled()) {
                    _controller->setEconomy(TFSXW1Enums::EconomyMode::Off);
                }
            }

            return;
        }
    }

    void TFSXW1Bridge::onRegisterChange(const RegistryTable::Register *reg) {
        if (
            0xFFFF == reg->value && (
                reg->address == TFSXW1Controller::Address::ActualTemp
                || reg->address == TFSXW1Controller::Address::OutdoorTemp
                || reg->address == TFSXW1Controller::Address::SetpointTemp
        )) {
            // do not report setpoint temp on fan mode or while sensors are not reporting valid data yet
            return;
        }

        if (reg->address == TFSXW1Controller::Address::ActualTemp) {
            uint32_t now = millis();

            if ((now - this->lastTempReportMillis) < 180000) {
                return;
            }
            
            this->lastTempReportMillis = now;
        }

        this->publishState(reg->address, this->valueToString(reg));

        if (
            TFSXW1Controller::Address::Power == reg->address
            || TFSXW1Controller::Address::Mode == reg->address
            || TFSXW1Controller::Address::SetpointTemp == reg->address
            || TFSXW1Controller::Address::ActualTemp == reg->address
        ) {
            this->publishActionState();
        }

        if (TFSXW1Controller::Address::Power == reg->address) {
            // Always clear pending auto power-on when any real power state arrives.
            // This keeps IR/manual OFF authoritative and prevents unexpected re-power.
            this->stopPowerOnRetry();

            // Workaround to get shown required mode shown immediately after turn off
            RegistryTable::Register* modeRegister = _controller->getRegister(TFSXW1Controller::Address::Mode);
            this->publishState(modeRegister->address, this->valueToString(modeRegister));

            return;
        }

        if (
            TFSXW1Controller::Address::Powerful == reg->address
            || TFSXW1Controller::Address::EconomyMode == reg->address
        ) {
            IMqttBridge::publishState("preset", _controller->isPowerfulEnabled() 
                ? "boost"
                : (_controller->isEconomyEnabled() ? "eco" : "none")
            );

            return;
        }

        struct FeatureRegistryRelation {
            TFSXW1Controller::Address featureAddress;
            TFSXW1Controller::Address registryAddress;
        };

        static constexpr FeatureRegistryRelation defaults[] = {
            { TFSXW1Controller::Address::VerticalAirflowDirectionCount, TFSXW1Controller::Address::VerticalAirflow },
            { TFSXW1Controller::Address::VerticalSwingSupported, TFSXW1Controller::Address::VerticalSwing },
            { TFSXW1Controller::Address::HorizontalAirflowDirectionCount, TFSXW1Controller::Address::HorizontalAirflow },
            { TFSXW1Controller::Address::HorizontalSwingSupported, TFSXW1Controller::Address::HorizontalSwing },
            { TFSXW1Controller::Address::PowerfulSupported, TFSXW1Controller::Address::Powerful },
            { TFSXW1Controller::Address::EconomyModeSupported, TFSXW1Controller::Address::EconomyMode },
            { TFSXW1Controller::Address::EnergySavingFanSupported, TFSXW1Controller::Address::EnergySavingFan },
            { TFSXW1Controller::Address::OutdoorUnitLowNoiseSupported, TFSXW1Controller::Address::OutdoorUnitLowNoise },
            { TFSXW1Controller::Address::MinimumHeatSupported, TFSXW1Controller::Address::MinimumHeat },
            { TFSXW1Controller::Address::HumanSensorSupported, TFSXW1Controller::Address::HumanSensor },
            { TFSXW1Controller::Address::CoilDrySupported, TFSXW1Controller::Address::CoilDry }
        };

        for (const auto& relation : defaults) {
            if (relation.featureAddress == reg->address) {
                if (_controller->isFeatureSupported(relation.featureAddress)) {
                    this->registerSwitch(relation.registryAddress);

                    if (
                        TFSXW1Controller::Address::VerticalSwingSupported == relation.featureAddress
                        || TFSXW1Controller::Address::HorizontalSwingSupported == relation.featureAddress
                        || TFSXW1Controller::Address::PowerfulSupported == relation.featureAddress
                        || TFSXW1Controller::Address::EconomyModeSupported == relation.featureAddress
                    ) {
                        this->registerClimateEntity();
                    }
                }

                break;
            }
        }
    }

    void TFSXW1Bridge::publishState(uint16_t address, const char* value)
    {
        IMqttBridge::publishState(this->addressToString(address), value);
    }

    const char* TFSXW1Bridge::addressToString(uint16_t address) {
        switch (address) {
            case TFSXW1Controller::Address::Power: return "power";
            case TFSXW1Controller::Address::Mode: return "mode";
            case TFSXW1Controller::Address::FanSpeed: return "fan";
            case TFSXW1Controller::Address::VerticalSwing: return "vertical_swing";
            case TFSXW1Controller::Address::VerticalAirflow: return "vertical_airflow";
            case TFSXW1Controller::Address::HorizontalSwing: return "horizontal_swing";
            case TFSXW1Controller::Address::HorizontalAirflow: return "horizontal_airflow";
            case TFSXW1Controller::Address::Powerful: return "powerful";
            case TFSXW1Controller::Address::EconomyMode: return "economy_mode";
            case TFSXW1Controller::Address::EnergySavingFan: return "energy_saving_fan";
            case TFSXW1Controller::Address::OutdoorUnitLowNoise: return "outdoor_unit_low_noise";
            case TFSXW1Controller::Address::SetpointTemp: return "temp";
            case TFSXW1Controller::Address::ActualTemp: return "actual_temp";
            case TFSXW1Controller::Address::OutdoorTemp: return "outdoor_temp";
            case TFSXW1Controller::Address::HumanSensor: return "human_sensor";
            case TFSXW1Controller::Address::MinimumHeat: return "minimum_heat";
            case TFSXW1Controller::Address::CoilDry: return "coil_dry";
            case TFSXW1Controller::Address::Defrosting: return "defrosting";
            default: {
                static char buffer[20];
                snprintf(buffer, sizeof(buffer), "address_%04X", static_cast<uint16_t>(address));

                return buffer;
            }
        }
    }

    const char* TFSXW1Bridge::valueToString(const RegistryTable::Register *reg) {
        switch (reg->address) {
            case TFSXW1Controller::Address::Power:
                switch (static_cast<TFSXW1Enums::Power>(reg->value)) {
                    case TFSXW1Enums::Power::On: return "on";
                    case TFSXW1Enums::Power::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::MinimumHeat:
                switch (static_cast<TFSXW1Enums::MinimumHeat>(reg->value)) {
                    case TFSXW1Enums::MinimumHeat::On: return "on";
                    case TFSXW1Enums::MinimumHeat::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::Mode:
                if (!this->isPoweringOn && !_controller->isPoweredOn()) {
                    return "off";
                }

                switch (static_cast<TFSXW1Enums::Mode>(reg->value)) {
                    case TFSXW1Enums::Mode::Auto: return "auto";
                    case TFSXW1Enums::Mode::Cool: return "cool";
                    case TFSXW1Enums::Mode::Dry: return "dry";
                    case TFSXW1Enums::Mode::Fan: return "fan_only";
                    case TFSXW1Enums::Mode::Heat: return "heat";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::FanSpeed:
                switch (static_cast<TFSXW1Enums::FanSpeed>(reg->value)) {
                    case TFSXW1Enums::FanSpeed::Auto: return "auto";
                    case TFSXW1Enums::FanSpeed::Quiet: return "quiet";
                    case TFSXW1Enums::FanSpeed::Low: return "low";
                    case TFSXW1Enums::FanSpeed::Medium: return "medium";
                    case TFSXW1Enums::FanSpeed::High: return "high";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::VerticalSwing:
                switch (static_cast<TFSXW1Enums::VerticalSwing>(reg->value)) {
                    case TFSXW1Enums::VerticalSwing::On: return "on";
                    case TFSXW1Enums::VerticalSwing::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::VerticalAirflow:
                switch (static_cast<TFSXW1Enums::VerticalAirflow>(reg->value)) {
                    case TFSXW1Enums::VerticalAirflow::Position1: return "1";
                    case TFSXW1Enums::VerticalAirflow::Position2: return "2";
                    case TFSXW1Enums::VerticalAirflow::Position3: return "3";
                    case TFSXW1Enums::VerticalAirflow::Position4: return "4";
                    case TFSXW1Enums::VerticalAirflow::Position5: return "5";
                    case TFSXW1Enums::VerticalAirflow::Position6: return "6";
                    // Off (0x0000) and swing (0x0020) have no position. "None" clears the HA select without an "Invalid option" error.
                    case TFSXW1Enums::VerticalAirflow::Swing: return "None";
                    default: return "None";
                }

                break;
            case TFSXW1Controller::Address::HorizontalSwing:
                switch (static_cast<TFSXW1Enums::HorizontalSwing>(reg->value)) {
                    case TFSXW1Enums::HorizontalSwing::On: return "on";
                    case TFSXW1Enums::HorizontalSwing::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::HorizontalAirflow:
                switch (static_cast<TFSXW1Enums::HorizontalAirflow>(reg->value)) {
                    case TFSXW1Enums::HorizontalAirflow::Position1: return "1";
                    case TFSXW1Enums::HorizontalAirflow::Position2: return "2";
                    case TFSXW1Enums::HorizontalAirflow::Position3: return "3";
                    case TFSXW1Enums::HorizontalAirflow::Position4: return "4";
                    case TFSXW1Enums::HorizontalAirflow::Position5: return "5";
                    case TFSXW1Enums::HorizontalAirflow::Position6: return "6";
                    // Off (0x0000) and swing (0x0020) have no position. "None" clears the HA select without an "Invalid option" error.
                    case TFSXW1Enums::HorizontalAirflow::Swing: return "None";
                    default: return "None";
                }

                break;
            case TFSXW1Controller::Address::Powerful:
                switch (static_cast<TFSXW1Enums::Powerful>(reg->value)) {
                    case TFSXW1Enums::Powerful::On: return "on";
                    case TFSXW1Enums::Powerful::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::EconomyMode:
                switch (static_cast<TFSXW1Enums::EconomyMode>(reg->value)) {
                    case TFSXW1Enums::EconomyMode::On: return "on";
                    case TFSXW1Enums::EconomyMode::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::EnergySavingFan:
                switch (static_cast<TFSXW1Enums::EnergySavingFan>(reg->value)) {
                    case TFSXW1Enums::EnergySavingFan::On: return "on";
                    case TFSXW1Enums::EnergySavingFan::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::OutdoorUnitLowNoise:
                switch (static_cast<TFSXW1Enums::OutdoorUnitLowNoise>(reg->value)) {
                    case TFSXW1Enums::OutdoorUnitLowNoise::On: return "on";
                    case TFSXW1Enums::OutdoorUnitLowNoise::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::CoilDry:
                switch (static_cast<TFSXW1Enums::CoilDry>(reg->value)) {
                    case TFSXW1Enums::CoilDry::On: return "on";
                    case TFSXW1Enums::CoilDry::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::HumanSensor:
                switch (static_cast<TFSXW1Enums::HumanSensor>(reg->value)) {
                    case TFSXW1Enums::HumanSensor::On: return "on";
                    case TFSXW1Enums::HumanSensor::Off: return "off";
                    default: return "unknown";
                }

                break;
            case TFSXW1Controller::Address::SetpointTemp: {
                static char str[8];
                snprintf(str, sizeof(str), "%u.%u", reg->value / 10, reg->value % 10);

                return str;
            }
                
            case TFSXW1Controller::Address::ActualTemp: {
                static char str[8];
                snprintf(str, sizeof(str), "%u.%u", (reg->value - 5025) / 100, (reg->value - 5025) % 100);

                return str;
            }

            case TFSXW1Controller::Address::OutdoorTemp: {
                int val = reg->value - 5025;
                static char str[8];
                snprintf(str, sizeof(str), "%d.%02d", val / 100, abs(val % 100));

                return str;
            }

            case TFSXW1Controller::Address::Defrosting: {
                switch (static_cast<TFSXW1Enums::Defrosting>(reg->value)) {
                    case TFSXW1Enums::Defrosting::On: return "on";
                    case TFSXW1Enums::Defrosting::Off: return "off";
                    default: return "unknown";
                }

                break;
            }

            default: {
                static char buffer[20];
                snprintf(buffer, sizeof(buffer), "%04X", static_cast<uint16_t>(reg->value));

                return buffer;
            }
        }
    }

    const TFSXW1Enums::Power TFSXW1Bridge::stringToEnum(TFSXW1Enums::Power def, const char *value) {
        if (0 == strcmp(value, "on")) {
            return TFSXW1Enums::Power::On;
        }

        return def;
    }

    const TFSXW1Enums::MinimumHeat TFSXW1Bridge::stringToEnum(TFSXW1Enums::MinimumHeat def, const char *value) {
        if (0 == strcmp(value, "on")) {
            return TFSXW1Enums::MinimumHeat::On;
        }

        return def;
    }

    const TFSXW1Enums::Mode TFSXW1Bridge::stringToEnum(TFSXW1Enums::Mode def, const char *value) {
        if (0 == strcmp(value, "cool")) {
            return TFSXW1Enums::Mode::Cool;
        } else if (0 == strcmp(value, "dry")) {
            return TFSXW1Enums::Mode::Dry;
        } else if (0 == strcmp(value, "fan_only")) {
            return TFSXW1Enums::Mode::Fan;
        } else if (0 == strcmp(value, "heat")) {
            return TFSXW1Enums::Mode::Heat;
        }

        return def;
    }

    const TFSXW1Enums::FanSpeed TFSXW1Bridge::stringToEnum(TFSXW1Enums::FanSpeed def, const char *value) {
        if (0 == strcmp(value, "auto")) {
            return TFSXW1Enums::FanSpeed::Auto;
        } else if (0 == strcmp(value, "quiet")) {
            return TFSXW1Enums::FanSpeed::Quiet;
        } else if (0 == strcmp(value, "low")) {
            return TFSXW1Enums::FanSpeed::Low;
        } else if (0 == strcmp(value, "medium")) {
            return TFSXW1Enums::FanSpeed::Medium;
        } else if (0 == strcmp(value, "high")) {
            return TFSXW1Enums::FanSpeed::High;
        }

        return def;
    }

    const TFSXW1Enums::VerticalAirflow TFSXW1Bridge::stringToEnum(TFSXW1Enums::VerticalAirflow def, const char *value) {
        if (0 == strcmp(value, "1") ) {
            return TFSXW1Enums::VerticalAirflow::Position1;
        } else if (strcmp(value, "2") == 0) {
            return TFSXW1Enums::VerticalAirflow::Position2;
        } else if (strcmp(value, "3") == 0) {
            return TFSXW1Enums::VerticalAirflow::Position3;
        } else if (strcmp(value, "4") == 0) {
            return TFSXW1Enums::VerticalAirflow::Position4;
        } else if (strcmp(value, "5") == 0) {
            return TFSXW1Enums::VerticalAirflow::Position5;
        } else if (strcmp(value, "6") == 0) {
            return TFSXW1Enums::VerticalAirflow::Position6;
        }

        return def;
    }

    const TFSXW1Enums::VerticalSwing TFSXW1Bridge::stringToEnum(TFSXW1Enums::VerticalSwing def, const char *value) {
        if (strcmp(value, "on") == 0) {
            return TFSXW1Enums::VerticalSwing::On;
        }

        return def;
    }

    const TFSXW1Enums::HorizontalAirflow TFSXW1Bridge::stringToEnum(TFSXW1Enums::HorizontalAirflow def, const char *value) {
        if (0 == strcmp(value, "1") ) {
            return TFSXW1Enums::HorizontalAirflow::Position1;
        } else if (strcmp(value, "2") == 0) {
            return TFSXW1Enums::HorizontalAirflow::Position2;
        } else if (strcmp(value, "3") == 0) {
            return TFSXW1Enums::HorizontalAirflow::Position3;
        } else if (strcmp(value, "4") == 0) {
            return TFSXW1Enums::HorizontalAirflow::Position4;
        } else if (strcmp(value, "5") == 0) {
            return TFSXW1Enums::HorizontalAirflow::Position5;
        } else if (strcmp(value, "6") == 0) {
            return TFSXW1Enums::HorizontalAirflow::Position6;
        }

        return def;
    }

    const TFSXW1Enums::HorizontalSwing TFSXW1Bridge::stringToEnum(TFSXW1Enums::HorizontalSwing def, const char *value) {
        if (strcmp(value, "on") == 0) {
            return TFSXW1Enums::HorizontalSwing::On;
        }

        return def;
    }

    const TFSXW1Enums::Powerful TFSXW1Bridge::stringToEnum(TFSXW1Enums::Powerful def, const char *value) {
        if (strcmp(value, "on") == 0) {
            return TFSXW1Enums::Powerful::On;
        }

        return def;
    }

    const TFSXW1Enums::EconomyMode TFSXW1Bridge::stringToEnum(TFSXW1Enums::EconomyMode def, const char *value) {
        if (strcmp(value, "on") == 0) {
            return TFSXW1Enums::EconomyMode::On;
        }

        return def;
    }

    const TFSXW1Enums::EnergySavingFan TFSXW1Bridge::stringToEnum(TFSXW1Enums::EnergySavingFan def, const char *value) {
        if (strcmp(value, "on") == 0) {
            return TFSXW1Enums::EnergySavingFan::On;
        }

        return def;
    }

    const TFSXW1Enums::OutdoorUnitLowNoise TFSXW1Bridge::stringToEnum(TFSXW1Enums::OutdoorUnitLowNoise def, const char *value) {
        if (strcmp(value, "on") == 0) {
            return TFSXW1Enums::OutdoorUnitLowNoise::On;
        }

        return def;
    }

    const TFSXW1Enums::CoilDry TFSXW1Bridge::stringToEnum(TFSXW1Enums::CoilDry def, const char *value) {
        if (strcmp(value, "on") == 0) {
            return TFSXW1Enums::CoilDry::On;
        }

        return def;
    }

    const TFSXW1Enums::HumanSensor TFSXW1Bridge::stringToEnum(TFSXW1Enums::HumanSensor def, const char *value) {
        if (strcmp(value, "on") == 0) {
            return TFSXW1Enums::HumanSensor::On;
        }

        return def;
    }

    void TFSXW1Bridge::publishActionState() {
        RegistryTable::Register* powerReg = _controller->getRegister(TFSXW1Controller::Address::Power);
        RegistryTable::Register* modeReg = _controller->getRegister(TFSXW1Controller::Address::Mode);
        RegistryTable::Register* setpointReg = _controller->getRegister(TFSXW1Controller::Address::SetpointTemp);
        RegistryTable::Register* actualReg = _controller->getRegister(TFSXW1Controller::Address::ActualTemp);

        if (nullptr == powerReg || nullptr == modeReg) {
            return;
        }

        const char* nextAction = "idle";

        bool isOff = !this->isPoweringOn && !_controller->isPoweredOn();
        if (isOff) {
            nextAction = "off";
        } else {
            TFSXW1Enums::Mode mode = static_cast<TFSXW1Enums::Mode>(modeReg->value);
            if (mode == TFSXW1Enums::Mode::Fan) {
                nextAction = "fan";
            } else if (mode == TFSXW1Enums::Mode::Dry) {
                nextAction = "drying";
            } else if (nullptr == setpointReg || nullptr == actualReg || setpointReg->value == 0xFFFF || actualReg->value == 0xFFFF) {
                if (mode == TFSXW1Enums::Mode::Cool) {
                    nextAction = "cooling";
                } else if (mode == TFSXW1Enums::Mode::Heat) {
                    nextAction = "heating";
                } else {
                    nextAction = "idle";
                }
            } else {
                float target_temp = setpointReg->value / 10.0f;
                float current_temp = (static_cast<int>(actualReg->value) - 5025) / 100.0f;
                constexpr float TEMPERATURE_TOLERANCE = 0.5f;

                if (mode == TFSXW1Enums::Mode::Cool) {
                    if (current_temp + TEMPERATURE_TOLERANCE >= target_temp) {
                        nextAction = "cooling";
                    } else {
                        nextAction = "idle";
                    }
                } else if (mode == TFSXW1Enums::Mode::Heat) {
                    if (current_temp - TEMPERATURE_TOLERANCE <= target_temp) {
                        nextAction = "heating";
                    } else {
                        nextAction = "idle";
                    }
                } else if (mode == TFSXW1Enums::Mode::Auto) {
                    if (current_temp >= target_temp + TEMPERATURE_TOLERANCE) {
                        nextAction = "cooling";
                    } else if (current_temp <= target_temp - TEMPERATURE_TOLERANCE) {
                        nextAction = "heating";
                    } else {
                        nextAction = "idle";
                    }
                } else {
                    nextAction = "idle";
                }
            }
        }

        if (this->lastAction != nextAction) {
            this->lastAction = nextAction;
            IMqttBridge::publishState("action", nextAction);
        }
    }

    void TFSXW1Bridge::resetEnergy() {
        _energyKwh = 0.0;

        _prefs.begin("fujitsu_energy", false);
        _prefs.putDouble("total-kwh-d", 0.0);
        _prefs.end();

        IMqttBridge::publishState("energy", "0.0000");

        this->debug("info", "Estimated energy counter reset");
    }

    void TFSXW1Bridge::updateEnergyEstimate(uint32_t now) {
        if (_controller == nullptr) {
            return;
        }

        RegistryTable::Register *modeReg = _controller->getRegister(TFSXW1Controller::Address::Mode);
        RegistryTable::Register *fanReg = _controller->getRegister(TFSXW1Controller::Address::FanSpeed);
        RegistryTable::Register *setpointReg = _controller->getRegister(TFSXW1Controller::Address::SetpointTemp);
        RegistryTable::Register *actualReg = _controller->getRegister(TFSXW1Controller::Address::ActualTemp);

        if (modeReg == nullptr || setpointReg == nullptr || actualReg == nullptr) {
            return;
        }

        const TFSXW1Enums::Mode mode = static_cast<TFSXW1Enums::Mode>(modeReg->value);
        const TFSXW1Enums::FanSpeed fan = fanReg != nullptr
                                              ? static_cast<TFSXW1Enums::FanSpeed>(fanReg->value)
                                              : TFSXW1Enums::FanSpeed::Auto;

        const float targetTemp = setpointReg->value / 10.0f;
        const float actualTemp = (static_cast<int>(actualReg->value) - 5025) / 100.0f;
        if (_lastUpdate == 0) {
            _lastUpdate = now;
            return;
        }

        const uint32_t elapsed = now - _lastUpdate;
        if (elapsed < 10000) {
            return;
        }

        const bool isPoweredOn = _controller->isPoweredOn();
        const bool needsTemps = isPoweredOn && (
            mode == TFSXW1Enums::Mode::Auto
            || mode == TFSXW1Enums::Mode::Cool
            || mode == TFSXW1Enums::Mode::Heat
        );

        if (needsTemps && (setpointReg->value == 0xFFFF || actualReg->value == 0xFFFF)) {
            // Nothing to estimate from: drop this interval, so it is not billed later
            _lastUpdate = now;
            return;
        }

        _powerWatts = isPoweredOn
                ? estimatePower(mode, fan, targetTemp, actualTemp)
                : _config.getStandbyPower();
        const double elapsedHours = elapsed / 3600000.0;

        _energyKwh += (_powerWatts / 1000.0) * elapsedHours;

        _lastUpdate = now;

        if ((now - _lastSave) >= 60000) {
            _prefs.begin("fujitsu_energy", false);
            _prefs.putDouble("total-kwh-d", _energyKwh);
            _prefs.end();

            _lastSave = now;
        }

        IMqttBridge::publishState("estimated_power", String(_powerWatts, 1).c_str());
        IMqttBridge::publishState("energy", String(_energyKwh, 4).c_str());
    }

    float TFSXW1Bridge::estimatePower(TFSXW1Enums::Mode mode,
                                      TFSXW1Enums::FanSpeed fan,
                                      float targetTemp,
                                      float actualTemp) {
        const float standby = _config.getStandbyPower();
        const float coolRated = _config.getNominalCoolPower();
        const float heatRated = _config.getNominalHeatPower();

        if (!_controller->isPoweredOn()) {
            return standby;
        }

        if (mode == TFSXW1Enums::Mode::Fan) {
            switch (fan) {
                case TFSXW1Enums::FanSpeed::Quiet: return 12.0f;
                case TFSXW1Enums::FanSpeed::Low: return 18.0f;
                case TFSXW1Enums::FanSpeed::Medium: return 28.0f;
                case TFSXW1Enums::FanSpeed::High: return 40.0f;
                case TFSXW1Enums::FanSpeed::Auto:
                default: return 22.0f;
            }
        }

        if (mode == TFSXW1Enums::Mode::Dry) {
            if (coolRated <= 0.0f) {
                return standby;
            }

            return coolRated * 0.30f;
        }

        float rated = 0.0f;
        // How far the room is from the setpoint, positive only while there is a demand
        float demand = 0.0f;

        switch (mode) {
            case TFSXW1Enums::Mode::Cool:
                rated = coolRated;
                demand = actualTemp - targetTemp;
                break;
            case TFSXW1Enums::Mode::Heat:
                rated = heatRated;
                demand = targetTemp - actualTemp;
                break;
            case TFSXW1Enums::Mode::Auto:
                rated = actualTemp > targetTemp ? coolRated : heatRated;
                demand = fabsf(actualTemp - targetTemp);
                break;
            default:
                return standby;
        }

        if (rated <= 0.0f) {
            return standby;
        }

        constexpr float DEAD_BAND = 0.5f;
        if (demand <= DEAD_BAND) {
            return standby;
        }
        const float effectiveDelta = demand - DEAD_BAND;
        float load = 0.0f;

        if (effectiveDelta <= 0.5f) {
            load = 0.20f;
        }
        else if (effectiveDelta <= 1.0f) {
            load = 0.30f;
        }
        else if (effectiveDelta <= 2.0f) {
            load = 0.45f;
        }
        else if (effectiveDelta <= 3.0f) {
            load = 0.65f;
        }
        else if (effectiveDelta <= 4.0f) {
            load = 0.82f;
        }
        else {
            load = 1.00f;
        }

        float power = rated * load;

        if (power < standby) {
            power = standby;
        }

        return power;
    }

    String TFSXW1Bridge::getMode() {
        if (_controller == nullptr) return "Auto";
        RegistryTable::Register *reg = _controller->getRegister(TFSXW1Controller::Address::Mode);
        if (reg == nullptr) return "Auto";
        if(!_controller->isPoweredOn()) return "Off";
        switch (static_cast<TFSXW1Enums::Mode>(reg->value)) {
            case TFSXW1Enums::Mode::Cool: return "Cool";
            case TFSXW1Enums::Mode::Dry: return "Dry";
            case TFSXW1Enums::Mode::Fan: return "Fan Only";
            case TFSXW1Enums::Mode::Heat: return "Heat";
            default: return "Auto";
        }
    }

    String TFSXW1Bridge::getFan() {
        if (_controller == nullptr) return "Auto";
        RegistryTable::Register *reg = _controller->getRegister(TFSXW1Controller::Address::FanSpeed);
        if (reg == nullptr) return "Auto";
        switch (static_cast<TFSXW1Enums::FanSpeed>(reg->value)) {
            case TFSXW1Enums::FanSpeed::Quiet: return "Quiet";
            case TFSXW1Enums::FanSpeed::Low: return "Low";
            case TFSXW1Enums::FanSpeed::Medium: return "Medium";
            case TFSXW1Enums::FanSpeed::High: return "High";
            default: return "Auto";
        }
    }

    float TFSXW1Bridge::getTargetTemp() {
        if (_controller == nullptr) return 0.0f;
        RegistryTable::Register *reg = _controller->getRegister(TFSXW1Controller::Address::SetpointTemp);
        return reg != nullptr ? reg->value / 10.0f : 0.0f;
    }

    float TFSXW1Bridge::getRoomTemp() {
        if (_controller == nullptr) return 0.0f;
        RegistryTable::Register *reg = _controller->getRegister(TFSXW1Controller::Address::ActualTemp);
        return reg != nullptr ? (static_cast<int>(reg->value) - 5025) / 100.0f : 0.0f;
    }

    float TFSXW1Bridge::getPowerWatts() {
        return _powerWatts;
    }

    double TFSXW1Bridge::getEnergyKwh() {
        return _energyKwh;
    }

    bool TFSXW1Bridge::isCommunicationOk() {
        return _controller != nullptr && _controller->isCommunicationOk();
    }
}