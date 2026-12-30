# Third-party notices

The code in this repository is licensed under Apache-2.0 (see `LICENSE`).

## ESP32 SDR Meter Reader

Everything in `sdr_meter_reader/src/upstream` is copied from
[esp32-sdr-meter](https://github.com/kedube/esp32-sdr-meter), and the files in
`sdr_meter_reader/src/app` and `sdr_meter_reader/src/page` started as copies from there. It is by
the same author and licensed under Apache-2.0.

## libairspy

The vendor request numbers and the "linearity" gain table in `sdr_meter_reader/src/app/airspy.c`
come from [libairspy](https://github.com/airspy/airspyone_host):

> Copyright (c) 2013, Michael Ossmann <mike@ossmann.com>
> Copyright (c) 2012, Jared Boone <jared@sharebrained.com>
> Copyright (c) 2014, Youssef Touil <youssef@airspy.com>
> Copyright (c) 2014, Benjamin Vernoux <bvernoux@airspy.com>
> Copyright (c) 2015, Ian Gilmour <ian@sdrsharp.com>
>
> All rights reserved.
>
> Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:
>
> Redistributions of source code must retain the above copyright notice, this list of conditions and the following disclaimer.
> Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the following disclaimer in the documentation and/or other materials provided with the distribution.
> Neither the name of AirSpy nor the names of its contributors may be used to endorse or promote products derived from this software without specific prior written permission.
>
> THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

## Meter drawings

The drawings of meters in `sdr_meter_reader/src/page/index.html` are simplified from
[Animated Appliances](https://github.com/kedube/ha-animated-appliances) by the same
author, and are licensed under Apache-2.0 here. The meters in `docs/images/hero.webp`
and the cards in `docs/images/cards-*.webp` are from there, too. The icons of the sidebar in
`hero.webp` are [Material Design Icons](https://github.com/Templarian/MaterialDesign), licensed under Apache-2.0.

## Meter protocols

The decoder was written for the ESP32 SDR Meter Reader from public descriptions of the
protocols. The packet layouts were documented by the
[rtlamr](https://github.com/bemasher/rtlamr) and
[rtl_433](https://github.com/merbanan/rtl_433) projects. Neither project's code
is included.

## librtlsdr and the GPL

The app uses [librtlsdr](https://osmocom.org/projects/rtl-sdr/wiki) for RTL-SDR radios. Its code is
not in this repository, but the built program is linked with it. This code stays under
Apache-2.0. Whoever passes on the built program or the container image has to follow the
GNU GPL for the program as a whole, in version 3, as version 2 does not go together with Apache-2.0.

## Container image

The image that Home Assistant builds also contains these, each under its own license and as Alpine
Linux packages them:

| Library | License |
| --- | --- |
| [libusb](https://libusb.info) | LGPL-2.1-or-later |
| [librtlsdr](https://osmocom.org/projects/rtl-sdr/wiki) | GPL-2.0-or-later |
| [libmosquitto](https://mosquitto.org) | EPL-2.0 or EDL-1.0 |
| [GNU libmicrohttpd](https://www.gnu.org/software/libmicrohttpd/) | LGPL-2.1-or-later |
| [cJSON](https://github.com/DaveGamble/cJSON) | MIT |
| [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) | Apache-2.0 or GPL-2.0-or-later |
| [Home Assistant's base image](https://github.com/home-assistant/docker-base) | Apache-2.0 and others |
