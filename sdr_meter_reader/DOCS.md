# SDR Meter Reader

## Set up

1. Install and start the app **Mosquitto broker**, if you have no MQTT broker yet. Home
   Assistant then finds it under **Settings → Devices & services**: add **MQTT** there.
2. Plug the Airspy or RTL-SDR with its antenna into a USB port. See [Where to plug it in](#where-to-plug-it-in).
3. Start this app and open **Meters** in the sidebar. **Readings** lists what is left to do.
4. Under **Meters**, type what your meter shows right now, and press **Add**. The page finds the
   meters whose reading fits, and sets the decimal point. Searching by ID works too, but the
   number printed on a meter is often not the ID it sends.
5. Press **Save**.

Each meter becomes a device of its own in Home Assistant, which you can choose in the Energy
dashboard. It has the reading, the meter's radio ID and when it was last seen. Some also have
a *Leak warning* or other sensors, depending on what they send.

There is nothing to set on the app's **Configuration** tab. All settings are on its page.

An electric meter may appear twice, as SCM and IDM, with different scales. Add only one.

**Badger ORION water meters** are a beta. Turn on **Also listen to Badger ORION water meters** under
**Meters**, **Find a meter**. The page then offers to change the frequency, which the older ones need.

**In Europe**, first choose **Europe (beta)** under **Meters**, **Find a meter**, and press
**Save**. Then type at least three digits of the number that is printed on the meter. If it says
*Encrypted, needs a key*, ask the company that reads the meter for its key.

## Show your meters on a dashboard

The readings work with any card. For a drawing of the meter itself, with your reading on its
display, use the utility meter cards from
**[Animated Appliances](https://github.com/kedube/ha-animated-appliances)**:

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

## Where to plug it in

- **Use a USB extension cable** of a meter or so. A Raspberry Pi and USB 3 devices disturb radio
  reception nearby, and meters are heard best at a window, away from metal.
- **Mind the power.** An Airspy may draw up to 500 mA, an RTL-SDR about 300 mA. A Raspberry Pi 5 gives all its USB
  devices together only 600 mA unless it has a 5 A supply. If you also have an SSD or a Zigbee
  stick there, use the 5 A supply or a USB hub with its own.
- It needs USB 2.0 high speed. On a Raspberry Pi 3, the USB ports share their capacity with
  Ethernet. Use 3 MHz bandwidth for an Airspy there (**Radio**, **Gain and frequency**).

## Airspy or RTL-SDR

The app finds either by itself when it starts. If both are there, it uses the Airspy. To change
that, choose the **Radio** under **Radio**, **Gain and frequency**.

- **If another app uses an RTL-SDR**, such as rtl_433 for sensors, and you have an Airspy for this
  one, choose **Airspy**. This app then never touches the RTL-SDR.
- **With two RTL-SDRs**, the app takes the first one that is free. You cannot choose which yet.
  Start the other app first.
- **An RTL-SDR hears 2.4 MHz at a time**, an Airspy up to 6 MHz. Most meters in North America change
  their frequency with every message, so an RTL-SDR hears fewer of them. As they send often, that
  is still enough for a fresh reading if the signal is good. **Automatic tuning** finds the
  best part of the band.
- **Bias tee**: *Power an external amplifier* also works with the RTL-SDR Blog V3 and V4L. Leave it
  off unless you have an amplifier that needs it, as it puts 4.5 V on the antenna socket.
- **RTL-SDR Blog V4L**: the app knows it by the maker and product names that are stored in it. If
  you changed them with `rtl_eeprom`, set them back to `RTLSDRBlog` and `Blog V4L`, or it hears
  nothing. The serial number does not matter.

## Coming from the ESP32

Your meters, and their history in Home Assistant, can move over:

1. On the board's page, save a backup under **Settings**, **Backup**, and note the entity IDs of
   your meters in Home Assistant.
2. Unplug the board. In Home Assistant, open **Settings → Devices & services → MQTT**, and delete
   the board's devices: its meters and *SDR Meter Reader*.
3. On this app's page, load the file under **Settings**, **Backup**, and press **Save**. It takes
   over the meters and the radio settings. Enter the keys of encrypted meters again.
4. Check that the new entities have the same entity IDs as before, and rename them if not. History
   and the Energy dashboard go by the entity ID.

Do step 2 before step 3: as long as the old entities exist, the new ones get other IDs, such as
`sensor.water_meter_2`.

You can also use both at the same time. The app uses its own base topic, `sdr-meter-reader`.

## Get the best reception

All of this is on the **Radio** page. Add your meters first.

- **Packet statistics** shows live how much the radio hears, also from your neighbors' meters.
- **Antenna placement** counts how often each of your meters is heard. Move the antenna, press
  **New spot** and wait about two minutes.
- **Automatic tuning** tries frequencies and gains and keeps the best. The page says how long it
  takes, and it goes on when you close the page.

Once a minute is plenty for a fresh reading.

## MQTT

The app asks Home Assistant for its broker. To use another one, choose **Another broker** under
**Settings**, **Home Assistant**.

| Topic | Content |
| --- | --- |
| `sdr-meter-reader/status` | `online` or `offline` |
| `sdr-meter-reader/meter/…` | The latest reading of each of your meters, retained |
| `sdr-meter-reader/receiver`, `…/system` | How the radio is doing, once a minute |
| `sdr-meter-reader/raw/…` | Messages of M-Bus meters as received, if you turn that on |

The last one is for [wmbusmeters](https://github.com/wmbusmeters/wmbusmeters), which knows more
European meters. Nobody has tried the two together yet.

## If something does not work

The page says what is wrong under **Readings**. The app's **Log** tab has more.

| What you see | What to do |
| --- | --- |
| *Waiting for a radio*, *for Airspy* or *for RTL-SDR* | Try another port or cable. **Settings → System → Hardware** lists all USB devices: look for `1d50` and `60a1` (Airspy), or `0bda` and `2838` (RTL-SDR). If it is there, see which **Radio** is chosen under **Radio**, **Gain and frequency**. |
| *Another app is using the Airspy* or *the RTL-SDR* | Only one program can. Stop the other one, such as rtl_433. |
| *Airspy* or *RTL-SDR is not responding* | Unplug it and plug it in again. If this happens often, the power supply may be too weak. |
| *Airspy did not connect at USB high speed* | Use another cable or port. |
| *Only …% of the radio signal arrives* | The computer is too busy. With an Airspy, choose 3 MHz bandwidth under **Radio**, **Gain and frequency**. |
| *Home Assistant has no MQTT broker yet* | Install and start the app **Mosquitto broker**. This app finds it within a minute. |
| Your meter is not in the list | Wait 15 minutes, and try the antenna near the meter. If it does not show up, record what the radio hears under **Radio**, **Packet capture**, and [report it](https://github.com/kedube/ha-sdr-meter-reader/issues). |

A capture contains IDs and readings of the meters nearby, also of your neighbors. Filter it down
to your meter before you publish it.

## Privacy and safety

- The app only receives. It cannot send anything to a meter.
- Everything stays in your home: it does not use the internet.
- Only administrators of your Home Assistant see the page in the sidebar.
- Settings, including keys of meters, are stored unencrypted in the app's data, and are part of
  Home Assistant's backups. Encrypt those.
