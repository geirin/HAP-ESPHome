<img src="https://github.com/user-attachments/assets/9939edca-202c-4794-aff1-b6f3d7962eb0" width="128" height="128">

# HAP-ESPHome [![Build](https://github.com/geirin/HAP-ESPHome/actions/workflows/build.yml/badge.svg?branch=pn7161)](https://github.com/geirin/HAP-ESPHome/actions/workflows/build.yml)

HomeKit support for ESPHome-based ESP32 devices

> [!NOTE]
> **This is a fork of [rednblkx/HAP-ESPHome](https://github.com/rednblkx/HAP-ESPHome) (branch `pn7161`).**
> It adds HomeKey on the NXP **PN7161** NFC controller and a set of fixes. See [PN7161.md](PN7161.md) for details.
>
> - **PN7161 support** (SPI through our `pn7160_spi`, or I2C through ESPHome's `pn7160_i2c`): Express mode (ECP), APDU exchange with iPhone and Apple Watch, one transaction per tap, automatic recovery of the NFC controller
> - **Safer lock handling:** Apple Home only shows a state the lock has confirmed; requests from Apple Home run in the ESPHome main loop
> - **HomeKey fixes:** Express mode works right after pairing, removing a person from the home removes their key, the reader's private key is never logged
> - **Diagnostics** as Home Assistant entities: keys, controllers, taps, NFC status
> - **Builds with ESPHome 2026.12** (ESP-IDF pinned to 5.5.6); deprecated ESPHome APIs replaced without changing HomeKit accessory IDs
> - **Examples** for an ESP32-C3 / ESP32-C6 door reader that operates a Home Assistant lock through an automation, so the device needs no permission to perform Home Assistant actions: [examples/](examples/), [home-assistant/](home-assistant/)
>
> **Status:** tested on hardware (carrier board rev E, ESP32-C3, PN7161 on SPI): HomeKit pairing, lock control,
> the failure cases, and HomeKey with iPhone and Apple Watch (Express and with Face ID; about 70 ms per tap,
> one unlock per tap, bank cards rejected), guest access added and removed, and removing the reader from
> Apple Home. See the [test checklist](PN7161.md#test-checklist).

## 1. Introduction

This project aims to bring HomeKit support to ESP32 devices flashed with an ESPHome configuration that will enable you to directly control the device from the Apple Home app without anything else inbetween.

Components can be imported like any other external components. ESPHome then downloads the `pn7161`
branch of this repository and checks for updates at most once a day:

```yaml
external_components:
  source: github://geirin/HAP-ESPHome@pn7161
  refresh: 1d
```

With a local clone, point to its `components` folder instead, as the files in [examples/](examples/) do:

```yaml
external_components:
  - source:
      type: local
      path: ../components
```

See [Components](#3-components) for documentation.

> [!IMPORTANT]  
> Some components like Bluetooth for example, take up a lot of space in RAM and will result in error during compiling, something like `section '.iram0.text' will not fit in region 'iram0_0_seg'` will be present in the log.

### Supported entity types

| Type   | Attributes                                                            | Notes                                                                                                                                               |
|--------|-----------------------------------------------------------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------|
| Lock   | Lock/Unlock                                                           | Homekey can be enabled with `pn532_spi`, or with a PN7161 through `pn7160_spi`/`pn7160_i2c` (see [PN7161.md](PN7161.md))                          |
| Light  | On/Off, Brightness, RGB, Color Temperature                            |                                                                                                                                                     |
| Switch | On/Off                                                                |                                                                                                                                                     |
| Sensor | Temperature, Humidity, Illuminance, Air Quality, CO2, CO, PM10, PM2.5 | `device_class` property has to be declared with the sensor type as per HASS [docs](https://www.home-assistant.io/integrations/sensor/#device-class) |
| Fan    | On/Off                                                                |                                                                                                                                                     |
| Climate | Heating/cooling mode, Current/Target temperature, Current/Target humidity | Humidity only if the climate entity supports it                                                                                                  |
| Binary sensor | Contact, Motion, Occupancy, Leak, Smoke, Carbon monoxide | Service chosen by `device_class` (motion, occupancy/presence, moisture, smoke, carbon_monoxide/gas); anything else is a contact sensor. Apple Home can notify on each |

## 2. Prerequisites

ESPHome 2026.12 or newer with the ESP-IDF framework, pinned to ESP-IDF 5.5.6. ESPHome 2026.12 uses
ESP-IDF 6.1 by default, which ships mbedTLS 4; the HomeKit SDK still uses the mbedTLS 3 API.

```yaml
esp32:
  board: <insert board id>
  framework:
    type: esp-idf
    version: 5.5.6
    sdkconfig_options:
      CONFIG_COMPILER_OPTIMIZATION_SIZE: y
```

`CONFIG_COMPILER_OPTIMIZATION_SIZE` is not functionally required but assists with the size optimization since a full configuration will take a lot of space.
`homekit_base` sets the options HomeKit needs itself (`CONFIG_LWIP_MAX_SOCKETS`, `CONFIG_MBEDTLS_HKDF_C`, SHA-512, a larger timer task stack), so they do not have to be in your configuration.

## 3. Components

| Component | Purpose |
|-----------|---------|
| `homekit_base` | HomeKit core: pairing, setup code, the bridge accessory |
| `homekit` | The accessories (lights, locks, switches, sensors, binary sensors, fans, climate) and HomeKey |
| `homekey_reader` | Interface between the HomeKey logic and an NFC reader; loaded automatically |
| `pn71xx` | ESPHome's PN7160/PN7161 core with Express mode (ECP) and APDU exchange added; replaces ESPHome's own and is used by `pn7160_spi` / ESPHome's `pn7160_i2c` |
| `pn7160_spi` | ESPHome's SPI bus class for the PN7160/PN7161; writes each frame in one transfer and keeps a trace of the last transfers for diagnosing NFCC errors |
| `pn532`, `pn532_spi` | ESPHome's PN532 components, slightly modified for HomeKey |

`pn71xx`, `pn7160_spi`, `pn532` and `pn532_spi` are copies of ESPHome components and are not guaranteed to follow later ESPHome changes. `pn71xx` is based on ESPHome 2026.12.2.

> [!TIP]
> For configuration examples, see [examples/](examples/) (HomeKey door reader) and [tests/](tests/) (PN532, and the other entity types)

### 3.1. `homekit_base`

> [!NOTE]  
> The `homekit_base` component does not have to included in the configuration unless you are interested in one of the properties listed below as it is automatically loaded by the `homekit` component

#### 3.1.1. Configuration variables:

- **port** (Optional, int): The port HomeKit should listen to - **Default:** `32042`
- **meta** (Optional): Bridge information
  - **name** (Optional, string): Name of the bridge accessory
  - **model** (Optional, string): Model name for the bridge accessory
  - **manufacturer** (Optional, string): Manufacturer name for the bridge accessory
  - **serial_number** (Optional, string): Serial number for the bridge accessory
  - **fw_rev** (Optional, string): Firmware revision for the bridge accessory
- **setup_code** (Optional, string): The HomeKit setup code in the format `XXX-XX-XXX` - **Default:** `159-35-728`
  **Change it.** The default is public, and anyone on your network can pair an unpaired device with it. The build fails on codes HomeKit does not allow (`123-45-678`, `876-54-321`, all digits equal) and warns when the default is used.
- **setup_id** (Optional, string): The Setup ID that can be used to generate a pairing QR Code - **Default:** `ES32`

Configuration Example:

```yaml

homekit_base:
  meta:
    name: "PRIMO"
    manufacturer: "AMICI&CO"
    model: "IMPERIUM"
    serial_number: "16161616"
    fw_rev: "0.16.2"
  setup_code: '482-19-736'   # example; pick your own
  setup_id: "ES32"
```

In Apple Home the accessories (lock, lights, ...) appear behind this bridge. To remove the device from
Apple Home, remove the bridge; a bridged accessory cannot be removed on its own. When the last controller
is removed, the HomeKey data on the reader is erased as well.

#### 3.1.2. Factory reset

`homekit_base` can also be used as a platform component for the button component to reset the HomeKit pairings, see example below:

  ```yaml
  button:
  - platform: homekit_base
    factory_reset:
      name: "Reset HomeKit pairings"
  ```
This will function like any regular button in ESPHome and therefore will be visible in the Web Interface and HASS.

### 3.2. `homekit`

This is what handles the accessory logic like syncing states between HomeKit and ESPHome and basic information (name, attributes, etc.).

#### 3.2.1. Configuration variables:

All entity types are optional; list the ones that should appear in Apple Home. A HomeKey reader needs `lock` (with `nfc_id`).

- **lock** (Optional): Array of Lock Entities
  - **id** (Required, [Lock](https://esphome.io/components/lock/)) - Id of the lock entity
  - **meta** (Optional): Accessory information
    - **name** (Optional, string): Name of the accessory, defaults to name of the entity
    - **model** (Optional, string): Model name for the accessory
    - **manufacturer** (Optional, string): Manufacturer name for the accessory
    - **serial_number** (Optional, string): Serial number for the accessory, defaults to internal object id
    - **fw_rev** (Optional, string): Firmware revision for the accessory
  - **nfc_id** (Optional, ID): Id of the NFC reader component (`pn532_spi`, `pn7160_spi` or `pn7160_i2c`), used for the HomeKey functionality
  - **on_hk_success** (Optional, [Action](https://esphome.io/automations/actions)): Action to be executed when Homekey is successfully authenticated
  - **on_hk_fail** (Optional, [Action](https://esphome.io/automations/actions)): Action to be executed when Homekey fails to authenticate
  - **hk_hw_finish**(Optional, string): Color of the Homekey card from the predefined `BLACK`, `SILVER`, `GOLD` and `TAN`, defaults to `BLACK`
 
  Example:
  ```yaml
  homekit:
    lock:
      - id: this_lock
        meta:
          manufacturer: "AMICI&CO"
          model: "IMPEDIO"
          serial_number: "42424242"
          fw_rev: "0.16.2"
        nfc_id: nfc_spi_module
        on_hk_success:
          lambda: |-
            ESP_LOGI("HEREHERE", "IssuerID: %s", x.c_str());
            ESP_LOGI("HEREHERE", "EndpointID: %s", y.c_str());
            id(test_light).toggle().perform();
        on_hk_fail:
          lambda: |-
            ESP_LOGI("GSDGSGS", "IT FAILED :(");
        hk_hw_finish: "SILVER"
  ```

- **light** (Optional): Array of Light entities
  - **id** (Required, [Light](https://esphome.io/components/light/)) - Id of the light entity
  - **meta** (Optional): Accessory information
    - **name** (Optional, string): Name of the accessory, defaults to name of the entity
    - **model** (Optional, string): Model name for the accessory
    - **manufacturer** (Optional, string): Manufacturer name for the accessory
    - **serial_number** (Optional, string): Serial number for the accessory, defaults to internal object id
    - **fw_rev** (Optional, string): Firmware revision for the accessory
   
  Example:
  ```yaml
  homekit:
    light:
      - id: desk_light
        meta:
          name: "RGB Light"
          manufacturer: "AMICI&CO"
          model: "IGNIS"
          serial_number: "42424242"
          fw_rev: "0.16.2"
  ```

- **switch** (Optional): Array of Switch entities
  - **id** (Required, [Switch](https://esphome.io/components/switch/)): Id of the switch entity
  - **meta** (Optional): Accessory information
    - **name** (Optional, string): Name of the accessory, defaults to name of the entity
    - **model** (Optional, string): Model name for the accessory
    - **manufacturer** (Optional, string): Manufacturer name for the accessory
    - **serial_number** (Optional, string): Serial number for the accessory, defaults to internal object id
    - **fw_rev** (Optional, string): Firmware revision for the accessory

  Example:
  ```yaml
  homekit:
    switch:
      - id: some_switch
        meta:
          manufacturer: "AMICI&CO"
          model: "TRANSMUTO"
          serial_number: "42424242"
          fw_rev: "0.16.2"
  ```

- **sensor** (Optional): Array of Sensor entities
  - **id** (Required, [Sensor](https://esphome.io/components/sensor/)): Id of the sensor entity
  - **temp_units** (Optional, string): `CELSIUS` or `FAHRENHEIT`, defaults to `CELSIUS`
  - **meta** (Optional): Accessory information
    - **name** (Optional, string): Name of the accessory, defaults to name of the entity
    - **model** (Optional, string): Model name for the accessory
    - **manufacturer** (Optional, string): Manufacturer name for the accessory
    - **serial_number** (Optional, string): Serial number for the accessory, defaults to internal object id
    - **fw_rev** (Optional, string): Firmware revision for the accessory

  Example:
  ```yaml
  homekit:
    sensor:
      - id: my_sensor
        meta:
          manufacturer: "AMICI&CO"
          model: "VARIO"
          serial_number: "42424242"
          fw_rev: "0.16.2"
  ```

- **fan** (Optional): Array of Fan Entities
  - **id** (Required, [Fan](https://esphome.io/components/fan/)): Id of the fan entity
  - **meta** (Optional): Accessory information
    - **name** (Optional, string): Name of the accessory, defaults to name of the entity
    - **model** (Optional, string): Model name for the accessory
    - **manufacturer** (Optional, string): Manufacturer name for the accessory
    - **serial_number** (Optional, string): Serial number for the accessory, defaults to internal object id
    - **fw_rev** (Optional, string): Firmware revision for the accessory

  Example:
  ```yaml
  homekit:
    fan:
      - id: my_fan
        meta:
          name: "Living Room Fan"
          manufacturer: "AMICI&CO"
          model: "VENTUS"
          serial_number: "42424242"
          fw_rev: "0.16.2"
  ```

- **climate** (Optional): Array of Climate Entities
  - **id** (Required, [Climate](https://esphome.io/components/climate/)): Id of the climate entity
  - **meta** (Optional): Accessory information, as for the other entity types

  Example:
  ```yaml
  homekit:
    climate:
      - id: my_thermostat
  ```

- **binary_sensor** (Optional): Array of Binary Sensor entities
  - **id** (Required, [Binary Sensor](https://esphome.io/components/binary_sensor/)): Id of the binary sensor entity
  - **meta** (Optional): Accessory information, as for the other entity types

  Example:
  ```yaml
  homekit:
    binary_sensor:
      - id: front_door_contact
  ```

## 4. HomeKey

> [!NOTE]
> PN532 only: if you notice an error in the logs that says `Can't decode message length.`, you can safely ignore it. The project is using a "hijacked" version of the official pn532 component and the message is part of the normal operation of it since it's meant to be used with "regular" NFC Tags.

### 4.1 Disclaimer

> [!WARNING]
> The functionality of Homekey is entirely based on reverse engineering since HomeKit specs stopped being available to hobbyists and therefore the entire functionality or parts of it might or might not break in the future and/or lack official features or any internal implementations.

### 4.2 Setup

> [!IMPORTANT]
> Supported readers: PN532 over SPI (`pn532_spi`) and NXP PN7161 over SPI or I2C (`pn7160_spi` / `pn7160_i2c`, see [PN7161.md](PN7161.md); only SPI has been tested). The names are ESPHome's and cover both chips. A PN7160 also works, but without Express mode (it has no ECP).

> [!NOTE]
> PN532: for quick reactions and to avoid issues, don't raise the `update_interval` over 500ms

PN532:

```yaml
spi:
  clk_pin: 4
  miso_pin: 5
  mosi_pin: 6

pn532_spi:
  id: nfc_spi_module
  cs_pin: 7
  update_interval: 100ms

homekit:
  lock:
    - id: <insert lock id>
      nfc_id: nfc_spi_module
```

PN7161 (pins as on [carrier board rev E](https://github.com/geirin/homekey-xiao-pn7161/tree/main/hardware/rev-E); complete configurations are in `examples/`):

```yaml
spi:
  clk_pin: GPIO4
  miso_pin: GPIO5
  mosi_pin: GPIO6

pn7160_spi:
  id: nfc_reader
  cs_pin: GPIO7
  irq_pin: GPIO3
  ven_pin: GPIO10
  data_rate: 1MHz   # plenty: a tap moves a few hundred bytes

homekit:
  lock:
    - id: <insert lock id>
      nfc_id: nfc_reader
```

## Support & Contributing

If you wish to contribute with a feature or a fix, a PR will be most welcomed

This fork: issues and pull requests at [geirin/HAP-ESPHome](https://github.com/geirin/HAP-ESPHome).

The original project is by [@rednblkx](https://github.com/rednblkx): you can :star: [rednblkx/HAP-ESPHome](https://github.com/rednblkx/HAP-ESPHome) or sponsor the author on [GitHub](https://github.com/sponsors/rednblkx).

You can also join the original project's [Discord server](https://discord.com/invite/VWpZ5YyUcm) where you will find a helpful and lovely community.

## Credits

[@kormax](https://github.com/kormax) - Homekey NFC protocol [research](https://github.com/kormax/apple-home-key), [ECP](https://github.com/kormax/apple-enhanced-contactless-polling) and [PoC](https://github.com/kormax/apple-home-key-reader)

[@kupa22](https://github.com/kupa22) - [Documenting](https://github.com/kupa22/apple-homekey) the HAP part for the Homekey

[ESPHome](https://github.com/esphome/esphome) - ESPHome and the PN532 and PN7160 components

[Espressif](https://github.com/espressif) - [esp-homekit-sdk](https://github.com/espressif/esp-homekit-sdk)

## License

This repository consists of multiple licenses since it contains some components (`pn532`, `pn532_spi` and `pn71xx`) originally from the [ESPHome](https://github.com/esphome/esphome) repository, please consult the LICENSE file in each folder in the [components](components) folder.
