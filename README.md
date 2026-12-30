![An electric, a gas and a water meter next to the app's page in Home Assistant, which shows the same readings](docs/images/hero.webp)

# SDR Meter Reader for Home Assistant

Many utility meters broadcast their reading by radio. This Home Assistant app turns an
Airspy Mini or an RTL-SDR on a USB port of your Raspberry Pi into a receiver for them, and
makes your electric, gas, water and heat meters devices in Home Assistant.

It is the [ESP32 SDR Meter Reader](https://github.com/kedube/esp32-sdr-meter) without the
ESP32: the same decoders, the same page and the same sensors, on the computer that you
already have.

**[Install it](#install)** ·
[Cards for Home Assistant](#show-your-meters-in-home-assistant) ·
[Documentation](sdr_meter_reader/DOCS.md) ·
[Releases](https://github.com/kedube/ha-sdr-meter-reader/releases)

- **Nothing to wire up.** Plug in the radio. It only listens, and needs no cloud service
  or account with your utility.
- **Finds your meter by its reading.** Type the number your meter shows, and the page picks
  it out of all the meters it hears.
- **Nothing to configure for MQTT.** It uses Home Assistant's own broker.
- **Each meter is a device of its own**, ready for the Energy dashboard.
- **Tunes itself.** It finds the frequency and gain where your meters are heard best, and
  helps you find the best place for the antenna.

> **Status: new, testers wanted.** The decoders are those of the ESP32 firmware, which has
> read real meters. The app around them has only been tested with a simulated Airspy and
> RTL-SDR so far, not with real ones on a Raspberry Pi. If you try it, please
> [tell how it went](https://github.com/kedube/ha-sdr-meter-reader/issues), also if it works.

## Screenshots

The app's page in Home Assistant, on a computer or a phone, in light or dark. The meters and
readings in all pictures here are made up.

<picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/readings-dark.webp"><img src="docs/images/readings-light.webp" width="860" alt="Readings page: four meters with the reading, a drawing, the use of the last 24 hours with its peak and a chart per hour, and a notice about a leak"></picture>

| Find your meter | Packets, antenna and tuning |
| --- | --- |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/meters-dark.webp"><img src="docs/images/meters-light.webp" width="420" alt="Meters page: typing 84213 finds the water meter that shows 84,213.5 gallons"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/radio-dark.webp"><img src="docs/images/radio-light.webp" width="420" alt="Radio page: a live chart of the packets that come in and how many are of each type, how often each meter is heard at this spot of the antenna, and the result of the automatic tuning"></picture> |
| **Settings** | **System health** |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/settings-dark.webp"><img src="docs/images/settings-light.webp" width="420" alt="Settings page: the connection to Home Assistant on the left, appearance and backup on the right"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/system-dark.webp"><img src="docs/images/system-light.webp" width="420" alt="System page: the processor load and a restart button on the left, the state of the radio and of the connection to Home Assistant on the right"></picture> |

## What you need

- Home Assistant OS on a 64-bit computer, such as a Raspberry Pi 4 or 5 or a mini PC
- One of these radios:
  - An Airspy Mini (an Airspy R2 should work, too). It hears 6 MHz at a time, and so more of the
    messages of meters that change their frequency all the time, as most in North America do.
  - An RTL-SDR Blog V3 or V4L (the V4, and others with an R820T, R820T2 or R860 tuner, should
    work, too). It costs much less and hears 2.4 MHz at a time.
- An antenna for about 915 MHz, or 868 MHz in Europe
- The app **Mosquitto broker**, or another MQTT broker

## Install

[![Add this repository to your Home Assistant.](https://my.home-assistant.io/badges/supervisor_add_addon_repository.svg)](https://my.home-assistant.io/redirect/supervisor_add_addon_repository/?repository_url=https%3A%2F%2Fgithub.com%2Fkedube%2Fha-sdr-meter-reader)

1. Press the button, or go to **Settings → Apps → App store**, choose **Repositories** in
   the **⋮** menu, and add `https://github.com/kedube/ha-sdr-meter-reader`.
2. Install **SDR Meter Reader** and start it. Home Assistant builds it on your computer,
   which can take several minutes on a Raspberry Pi.
3. Plug in the radio with its antenna, and open **Meters** in the sidebar.

The [documentation](sdr_meter_reader/DOCS.md) has the rest: finding your meters, moving over
from the ESP32, reception and problems.

## Show your meters in Home Assistant

The readings work with any card. For a drawing of the meter itself, with your reading on its
display, use the utility meter cards from
**[Animated Appliances](https://github.com/kedube/ha-animated-appliances)**:

<picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/cards-dark.webp"><img src="docs/images/cards-light.webp" alt="Electric, gas and water meter cards with today, yesterday, the reading, the meter ID and a chart of the last 14 days"></picture>

| Card | Draws |
| --- | --- |
| `custom:revelo-meter-card` | Landis+Gyr Revelo electric meter |
| `custom:ac250-gas-meter-card` | Sensus R-275 or American Meter AC-250 gas meter |
| `custom:neptune-water-meter-card` | Neptune E-Coder water meter, with its leak and reverse-flow checks |

1. [Install the cards](https://github.com/kedube/ha-animated-appliances#install),
   version 1.30 or newer.
2. Add one to a dashboard. It finds your meter by itself:

   ```yaml
   type: custom:neptune-water-meter-card
   ```

If you have two meters of the same kind, choose one in the card's `device` setting.
The use right now is an estimate from the last few readings. More under
[Meters read by radio](https://github.com/kedube/ha-animated-appliances#meters-read-by-radio).

## Which meters work?

| Where | Meters |
| --- | --- |
| North America | Itron with SCM, SCM+, IDM or NetIDM, and Neptune with R900. Badger ORION as a beta. |
| Europe (beta) | Wireless M-Bus on 868.95 MHz, modes T1 and C1. Encrypted ones need their key. |

It cannot read most "smart grid" mesh electric meters, Sensus FlexNet, Landis+Gyr Gridstream,
cellular meters or LoRaWAN. More under
[Will it work with my meters?](https://github.com/kedube/esp32-sdr-meter#will-it-work-with-my-meters)

## For developers

| Folder | What is there |
| --- | --- |
| `sdr_meter_reader` | The app as Home Assistant builds it |
| `sdr_meter_reader/src/app` | The Linux part: USB, MQTT, web server, settings |
| `sdr_meter_reader/src/page` | The web page |
| `sdr_meter_reader/src/upstream` | Decoders and meter logic, copied from the ESP32 firmware. Change them there. |
| `sdr_meter_reader/src/compat` | The few ESP-IDF functions that those need, for Linux |
| `sdr_meter_reader/test` | Tests of the whole program with made-up signals and a real MQTT broker |

Run all tests:

```sh
docker build --target test sdr_meter_reader
```

Take over a new version of the decoders:

```sh
tools/sync_upstream.py --ref main
```

### Releases

GitHub tests every push to `main` on both kinds of processor. To publish a version, open
**Actions**, **Release**, press **Run workflow** and choose:

| | Example |
| --- | --- |
| **minor** | 0.01 → 0.02, and 0.99 → 1.00 |
| **major** | 0.42 → 1.00 |

If the tests pass, it sets the version in `config.yaml`, adds the tag and publishes the release.
Home Assistant then offers the update. What is new comes from `## Unreleased` at the top of
[CHANGELOG.md](sdr_meter_reader/CHANGELOG.md) if you add that, or else from the titles of the
commits since the last version.

## License

[Apache-2.0](LICENSE). See also the [third-party notices](THIRD_PARTY_NOTICES.md).
