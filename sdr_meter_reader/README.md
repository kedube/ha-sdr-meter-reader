# SDR Meter Reader

Many utility meters broadcast their reading by radio. With an Airspy Mini or an RTL-SDR, such
as the RTL-SDR Blog V3 or V4L, on a USB port, this app receives them and makes your electric,
gas, water and heat meters devices in Home Assistant, ready for the Energy dashboard.

- Finds your meter by the number that it shows.
- Uses Home Assistant's MQTT broker by itself.
- Finds the best frequency and gain, and helps you place the antenna.

Reads SCM, SCM+, IDM, NetIDM and R900 meters in North America. Badger ORION and wireless
M-Bus in Europe are a beta.
