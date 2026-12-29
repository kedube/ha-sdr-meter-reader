# SDR Meter Reader

## Set up

1. Install and start the app **Mosquitto broker**, if you have no MQTT broker yet. Home
   Assistant then finds it under **Settings → Devices & services**: add **MQTT** there.
2. Plug the Airspy with its antenna into a USB port. See [Where to plug it in](#where-to-plug-it-in).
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

## Where to plug it in

- **Use a USB extension cable** of a meter or so. A Raspberry Pi and USB 3 devices disturb radio
  reception nearby, and meters are heard best at a window, away from metal.
- **Mind the power.** The Airspy may draw up to 500 mA. A Raspberry Pi 5 gives all its USB
  devices together only 600 mA unless it has a 5 A supply. If you also have an SSD or a Zigbee
  stick there, use the 5 A supply or a USB hub with its own.
- It needs USB 2.0 high speed. On a Raspberry Pi 3, the USB ports share their capacity with
  Ethernet. Use 3 MHz bandwidth there (**Radio**, **Gain and frequency**).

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
| *Waiting for Airspy* | Try another port or cable. **Settings → System → Hardware** lists all USB devices: look for `1d50` and `60a1`. |
| *Another app is using the Airspy* | Only one program can. Stop the other one. |
| *Airspy is not responding* | Unplug it and plug it in again. If this happens often, the power supply may be too weak. |
| *Airspy did not connect at USB high speed* | Use another cable or port. |
| *Only …% of the radio signal arrives* | The computer is too busy. Choose 3 MHz bandwidth under **Radio**, **Gain and frequency**. |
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
