# nRF Sniffer for 802.15.4

This project's copy retains the capture plugin and the nRF52840 DK/dongle
firmware images used with the COMPE 662 hardware. Images for other SoCs and
installer/archive downloads are not bundled. The upstream support notes below
cover more hardware than the images retained in this repository.

This repository contains firmware and Wireshark extcap plugin and Python script that can be used with Nordic Semiconductor SoCs supporting IEEE 802.15.4 for sniffing 802.15.4 packets.

The software provided has been tested with the nRF52840 DK, the nRF52840 Dongle, the nRF5340 DK and the nRF54LM20 Dongle and with the following operating systems:
* Ubuntu 20.04
* Windows 10
* macOS Mojave

## Dependencies
* Wireshark 4.0 or later (Ubuntu package `wireshark`)
* pySerial (Ubuntu package `python-serial` or `python3-serial`)

## Quick start guide

To start using the nRF Sniffer, you must program the firmware, install Wireshark, and configure the nRF Sniffer capture plugin.
See Nordic Semiconductor's [nRF Sniffer for 802.15.4 user guide](https://infocenter.nordicsemi.com/topic/ug_sniffer_802154/UG/sniffer_802154/intro_802154.html) for detailed instructions and complete documentation.

## Firmware source code

The source code of the nRF Sniffer for 802.15.4 firmware is available in the [nRF Connect SDK](https://github.com/nrfconnect/sdk-nrf/tree/v2.6.0/samples/peripheral/802154_sniffer).
