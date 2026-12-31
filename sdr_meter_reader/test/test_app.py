#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Runs the real program with a made-up radio signal and a real MQTT broker.

    test/test_app.py --build <build folder> --page src/page/index.html

Needs mosquitto with its clients, and openssl. `docker build --target test` has all of it.
"""
import argparse
import json
import os
import pathlib
import re
import socket
import subprocess
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request

ARGS = None
USER, PASSWORD = "reader", 'pa"ss wörd'
PORT, BROKER, TLS_BROKER = 18099, 11883, 18883


def wait_for(what, seconds, check):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        found = check()
        if found:
            return found
        time.sleep(0.1)
    raise AssertionError(f"not within {seconds} s: {what}")


class Broker:
    """Mosquitto, and all that anybody has said there."""

    def __init__(self, folder):
        self.folder = folder
        run = lambda *a: subprocess.run(a, cwd=folder, check=True, capture_output=True)
        run("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=Test CA", "-keyout", "ca.key", "-out", "ca.crt")
        run("openssl", "req", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=localhost", "-keyout", "broker.key", "-out", "broker.csr")
        (folder / "names").write_text("subjectAltName=DNS:localhost,IP:127.0.0.1")
        run("openssl", "x509", "-req", "-in", "broker.csr", "-CA", "ca.crt", "-CAkey", "ca.key", "-CAcreateserial", "-days", "2", "-extfile", "names", "-out", "broker.crt")
        run("mosquitto_passwd", "-b", "-c", "users", USER, PASSWORD)
        (folder / "mosquitto.conf").write_text(
            f"per_listener_settings false\nallow_anonymous false\npassword_file {folder}/users\nuser root\n"
            f"listener {BROKER} 127.0.0.1\nlistener {TLS_BROKER} 127.0.0.1\n"
            f"certfile {folder}/broker.crt\nkeyfile {folder}/broker.key\n")
        self.said, self.lock = [], threading.Lock()
        self.start()

    def start(self):
        self.server = subprocess.Popen(["mosquitto", "-c", self.folder / "mosquitto.conf"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        wait_for("the broker", 10, lambda: is_open(BROKER))
        self.ears = subprocess.Popen(["mosquitto_sub", "-p", str(BROKER), "-u", USER, "-P", PASSWORD, "-t", "#", "-F", "%t %r %p"], stdout=subprocess.PIPE, text=True)
        threading.Thread(target=self.listen, args=[self.ears.stdout], daemon=True).start()

    def listen(self, lines):
        for line in lines:
            topic, retained, text = line.rstrip("\n").split(" ", 2)
            with self.lock:
                self.said.append((topic, text))

    def stop(self):
        for p in (self.ears, self.server):
            p.terminate()
            p.wait(10)
        self.ears.stdout.close()

    def forget(self):
        with self.lock:
            self.said.clear()

    def last(self, topic):
        with self.lock:
            return next((text for t, text in reversed(self.said) if t == topic), None)

    def wait(self, topic, seconds=10):
        wait_for(topic, seconds, lambda: self.last(topic) is not None)
        return self.last(topic)

    def wait_json(self, topic, seconds=10):
        return json.loads(self.wait(topic, seconds))

    def topics(self):
        with self.lock:
            return {t for t, text in self.said}


def is_open(port, host="127.0.0.1"):
    with socket.socket() as s:
        s.settimeout(1)
        return s.connect_ex((host, port)) == 0


class App:
    def __init__(self, data, *options, environment={}):
        self.data = data
        self.command = [ARGS.build / "sdr-meter-reader", "--data", data, "--page", ARGS.page, "--port", str(PORT), *options]
        self.environment = {**os.environ, **environment}
        self.start()

    def start(self):
        self.process = subprocess.Popen(self.command, env=self.environment)
        wait_for("the page", 10, lambda: is_open(PORT))

    def stop(self):
        if self.process.poll() is None:
            self.process.terminate()
        return self.process.wait(10)

    def request(self, path, body=None, headers=None, host="127.0.0.1"):
        data = None if body is None else body if isinstance(body, bytes) else json.dumps(body).encode()
        request = urllib.request.Request(f"http://{host}:{PORT}{path}", data, headers if headers is not None else {"Content-Type": "application/json"})
        try:
            with urllib.request.urlopen(request, timeout=20) as reply:
                return reply.status, reply.headers, reply.read()
        except urllib.error.HTTPError as e:
            with e:
                return e.code, e.headers, e.read()

    def get(self, path):
        status, _, text = self.request(path)
        assert status == 200, (path, status, text)
        return json.loads(text)

    def post(self, path, body):
        """What the user gets to see, or None if there was no problem."""
        status, _, text = self.request(path, body)
        return None if status == 200 else text.decode()

    def restarts(self, body):
        status, _, text = self.request("/api/config", body)
        assert status == 200, text
        assert json.loads(text) == {"restart": True}, text
        assert self.process.wait(10) == 0
        self.start()

    def heard(self):
        return {(h["protocol"], h["id"]): h for h in self.get("/api/status")["heard"]}


class Case(unittest.TestCase):
    signal = "america"
    radio = "3000000"
    settings = {"iq_rate": 3000000}

    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        folder = pathlib.Path(cls.temp.name)
        for name in ("broker", "data"):
            (folder / name).mkdir()
        cls.broker = Broker(folder / "broker")
        cls.addClassCleanup(cls.broker.stop)
        cls.ca = (folder / "broker" / "ca.crt").read_text()
        recording = folder / "signal"
        subprocess.run([ARGS.build / "make_signal", cls.signal, cls.radio, "2", recording], check=True)
        (folder / "data" / "settings.json").write_text(json.dumps(cls.settings))
        # What Home Assistant answers.
        cls.home = folder / "home.json"
        cls.set_home(PASSWORD)
        (folder / "find").write_text(f"#!/bin/sh\nexec cat {cls.home}\n")
        (folder / "find").chmod(0o755)
        cls.folder = folder
        cls.app = cls.start_app("--broker-command", folder / "find")
        cls.addClassCleanup(cls.app.stop)
        node = folder / "data" / "node_id"
        cls.node = wait_for("the app's ID", 5, lambda: node.exists() and node.read_text())

    @classmethod
    def start_app(cls, *options):
        return App(cls.folder / "data", "--replay", cls.folder / "signal", *options)

    @classmethod
    def set_home(cls, password):
        cls.home.write_text(json.dumps({"result": "ok", "data": {"addon": "core_mosquitto", "host": "localhost", "port": BROKER, "ssl": False,
                                                                 "protocol": "3.1.1", "username": USER, "password": password}}))

    def discovery(self, component, what):
        return self.broker.wait_json(f"homeassistant/{component}/{self.node}/{what}/config")


class America(Case):
    METERS = [
        {"protocol": "SCM", "id": 12345678, "name": "Power", "kind": "electric", "unit": "kWh", "scale": 0.01, "bcd": False},
        {"protocol": "R900", "id": 1550000001, "name": "Water", "kind": "water", "unit": "gal", "scale": 0.1, "bcd": False},
    ]

    def first_data(self, page):
        """What the page shows first, and the page without it."""
        start = page.index(b'id="first">') + 11
        end = page.index(b"</script>", start)
        return json.loads(page[start:end]), page[:start] + page[end:]

    def test_1_page(self):
        status, headers, page = self.app.request("/")
        self.assertEqual(status, 200)
        self.assertEqual(headers["Cache-Control"], "no-store")
        first, rest = self.first_data(page)
        self.assertEqual(rest, pathlib.Path(ARGS.page).read_bytes())
        self.assertEqual(first["config"], self.app.get("/api/config"))
        self.assertEqual(first["status"].keys(), self.app.get("/api/status").keys())
        self.assertEqual(first["history"].keys(), self.app.get("/api/history").keys())
        self.assertIn("frame-ancestors 'self'", headers["Content-Security-Policy"])
        self.assertEqual(headers["Content-Security-Policy"].count("'sha256-"), page.count(b"<script>"))
        self.assertNotRegex(page.decode(), r"""["'`(]/api/""", "Home Assistant shows the page in a folder")
        self.assertEqual(self.app.request("/nothing")[0], 404)
        self.assertEqual(self.app.request("/api/config/../../etc/passwd")[0], 404)

    def test_2_only_home_assistant_may_connect(self):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            try:
                s.connect(("192.0.2.1", 9))
            except OSError:
                self.skipTest("there is no network")
            other = s.getsockname()[0]
        with self.assertRaises(OSError):
            self.app.request("/api/status", host=other)

    def test_3_bad_requests(self):
        self.assertEqual(self.app.request("/api/config", b"{}", {"Content-Type": "text/plain"})[0], 400)
        self.assertEqual(self.app.post("/api/config", b"{"), "Not valid JSON")
        self.assertEqual(self.app.request("/api/config", b" " * 100000)[0], 413)
        self.assertEqual(self.app.post("/api/config", {"gain": 99}), "Gain must be between 0 and 21")
        self.assertEqual(self.app.post("/api/config", {"receiver": "other"}), "Radio must be auto, airspy or rtlsdr")
        self.assertEqual(self.app.post("/api/config", {"base_topic": "a/#"}), "MQTT topics must not be empty or contain spaces, +, # or $")
        self.assertEqual(self.app.get("/api/config")["gain"], 18)
        self.assertEqual(self.app.get("/api/config")["receiver"], "auto")

    def test_4_chunked_request(self):
        """This is how the requests may come from Home Assistant."""
        body = json.dumps({"gain": 17}).encode()
        with socket.create_connection(("127.0.0.1", PORT), 5) as s:
            s.sendall(b"POST /api/config HTTP/1.1\r\nHost: x\r\nContent-Type: application/json\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
            for part in (body[:5], body[5:]):
                s.sendall(b"%x\r\n%s\r\n" % (len(part), part))
                time.sleep(0.1)
            s.sendall(b"0\r\n\r\n")
            self.assertIn(b"200 OK", s.recv(1000))
        self.assertEqual(self.app.get("/api/config")["gain"], 17)
        self.assertIsNone(self.app.post("/api/config", {"gain": 18}))

    def test_5_hears_meters(self):
        want = {("SCM", 12345678): 4452670, ("SCM+", 87001234): 73120, ("IDM", 55512345): 1029384, ("R900", 1550000001): 946730}
        wait_for("all meters", 15, lambda: want.keys() <= self.app.heard().keys())
        heard = self.app.heard()
        self.assertEqual({k: heard[k]["raw"] for k in want}, want)
        receiver = wait_for("the statistics", 15, lambda: (r := self.app.get("/api/status")["receiver"])["rate_percent"] and r)
        self.assertTrue(receiver["streaming"])
        self.assertAlmostEqual(receiver["rate_percent"], 100, delta=5)
        self.assertAlmostEqual(receiver["rate_msps"], 6, delta=0.3)
        self.assertEqual(receiver["bandwidth"], 3000000)

    def test_6_home_assistant(self):
        wait_for("the connection", 15, lambda: self.app.get("/api/status")["mqtt_connected"])
        self.assertEqual(self.app.get("/api/status")["mqtt"]["broker"], f"localhost:{BROKER}")
        self.assertRegex(self.node, r"^sdrmeter_[0-9a-f]{6}$")
        self.assertEqual(self.broker.wait("sdr-meter-reader/status"), "online")
        self.assertEqual(self.discovery("binary_sensor", "receiving")["device"]["identifiers"], self.node)

        self.assertIsNone(self.app.post("/api/config", {"meters": self.METERS}))
        power = self.discovery("sensor", "scm_12345678")
        self.assertEqual((power["device_class"], power["state_class"], power["unit_of_measurement"]), ("energy", "total_increasing", "kWh"))
        self.assertEqual(power["unique_id"], f"{self.node}_scm_12345678")
        self.assertEqual(power["availability_topic"], "sdr-meter-reader/status")
        self.assertEqual(power["device"]["via_device"], self.node)
        reading = self.broker.wait_json(power["state_topic"], 15)
        self.assertEqual((reading["value"], reading["raw"], reading["protocol"], reading["meter_id"]), (44526.7, 4452670, "SCM", 12345678))
        water = self.discovery("sensor", "r900_1550000001")
        reading = self.broker.wait_json(water["state_topic"], 15)
        self.assertEqual((reading["value"], reading["leak_now"], reading["leak"]), (94673, 1, 2))
        self.assertEqual(self.discovery("binary_sensor", "r900_1550000001_leak_warning")["device_class"], "problem")
        self.assertRegex(reading["last_seen"], r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\+00:00$")

        self.assertIsNone(self.app.post("/api/config", {"meters": self.METERS[:1]}))
        for topic in ("homeassistant/sensor/%s/r900_1550000001/config" % self.node, water["state_topic"]):
            wait_for(topic + " is removed", 5, lambda: self.broker.last(topic) == "")

        tricky = "</script><script>x"
        self.assertIsNone(self.app.post("/api/config", {"meters": [{**self.METERS[0], "name": tricky}]}))
        first, rest = self.first_data(self.app.request("/")[2])
        self.assertEqual(first["config"]["meters"][0]["name"], tricky)
        self.assertEqual(rest, pathlib.Path(ARGS.page).read_bytes())
        self.assertIsNone(self.app.post("/api/config", {"meters": self.METERS[:1]}))

    def test_7_broker_test(self):
        test = lambda uri, user=USER, password=PASSWORD, **more: self.app.post("/api/mqtt/test", {"mqtt_uri": uri, "mqtt_user": user, "mqtt_pass": password, **more})
        self.assertIsNone(test(f"mqtt://127.0.0.1:{BROKER}"))
        self.assertRegex(test(f"mqtt://127.0.0.1:{BROKER}", password="wrong"), "does not accept this user name")
        self.assertRegex(test("mqtt://127.0.0.1:1"), "no MQTT broker on this port")
        self.assertRegex(test("mqtt://nothing.invalid"), "No device with this name")
        self.assertRegex(test("mqtt://127.0.0.1:x"), "not a valid address")
        self.assertRegex(test(f"mqtt://127.0.0.1:{PORT}"), "is not an MQTT broker")
        self.assertRegex(test(f"mqtts://127.0.0.1:{BROKER}"), "No secure connection")
        self.assertRegex(test(f"mqtts://localhost:{TLS_BROKER}"), "not from a public authority")
        self.assertIsNone(test(f"mqtts://localhost:{TLS_BROKER}", mqtt_ca=self.ca))
        self.assertIsNone(test(f"mqtts://127.0.0.1:{TLS_BROKER}", mqtt_ca=self.ca))
        self.assertRegex(test(f"mqtts://ip6-localhost:{TLS_BROKER}", mqtt_ca=self.ca) or "", "No device|another address|does not answer|no MQTT broker")
        self.assertRegex(test(f"mqtts://localhost:{TLS_BROKER}", mqtt_ca="nonsense"), "not a certificate")

    def test_8_broker_comes_back(self):
        """Also with another password, as after it was installed again."""
        connections = self.app.get("/api/status")["mqtt"]["connected_s"]
        self.assertGreaterEqual(connections, 0)
        self.broker.stop()
        wait_for("the end of the connection", 10, lambda: not self.app.get("/api/status")["mqtt_connected"])
        self.broker.forget()
        subprocess.run(["mosquitto_passwd", "-b", self.broker.folder / "users", USER, "another"], check=True)
        self.set_home("another")
        self.broker.server = subprocess.Popen(["mosquitto", "-c", self.broker.folder / "mosquitto.conf"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        wait_for("the new connection", 30, lambda: self.app.get("/api/status")["mqtt_connected"])
        self.broker.server.terminate()
        self.broker.server.wait(10)
        subprocess.run(["mosquitto_passwd", "-b", self.broker.folder / "users", USER, PASSWORD], check=True)
        self.set_home(PASSWORD)
        self.broker.start()
        wait_for("the old connection", 30, lambda: self.app.get("/api/status")["mqtt_connected"])
        self.assertEqual(self.broker.wait_json("sdr-meter-reader/meter/scm_12345678")["value"], 44526.7)

    def test_9_restart_and_own_broker(self):
        own = {"mqtt_uri": f"mqtts://localhost:{TLS_BROKER}", "mqtt_user": USER, "mqtt_pass": PASSWORD, "mqtt_ca": self.ca, "base_topic": "home/meters"}
        self.app.restarts(own)
        self.assertEqual(self.broker.wait("sdr-meter-reader/status"), "offline")
        self.assertEqual(self.broker.wait("home/meters/status", 15), "online")
        self.assertEqual(self.broker.wait_json("home/meters/meter/scm_12345678", 15)["value"], 44526.7)
        self.assertEqual((self.app.data / "node_id").read_text(), self.node)
        status, config = self.app.get("/api/status"), self.app.get("/api/config")
        self.assertTrue(status["mqtt"]["tls"] and status["mqtt"]["own_certificate"])
        self.assertTrue(config["mqtt_pass_set"])
        self.assertNotIn(json.dumps(PASSWORD), json.dumps(config))
        self.assertEqual((self.app.data / "settings.json").stat().st_mode & 0o777, 0o600)
        self.assertRegex(self.app.post("/api/config", {"mqtt_uri": "mqtt://192.0.2.1"}), "Enter the MQTT password again")

        self.app.restarts({"mqtt_uri": "", "mqtt_user": "", "mqtt_pass": "", "mqtt_ca": "", "base_topic": "sdr-meter-reader"})
        wait_for("the automatic broker", 15, lambda: self.app.get("/api/status")["mqtt_connected"])
        self.assertFalse(self.app.get("/api/status")["mqtt"]["tls"])

    def test_a_capture_and_tuning(self):
        self.assertIsNone(self.app.post("/api/capture", {}))
        time.sleep(3)
        capture = self.app.get("/api/capture?after=0")
        self.assertTrue(capture["on"])
        self.assertIn(12345678, [p["id"] for p in capture["packets"]])
        self.assertIsNone(self.app.post("/api/capture", {"stop": True}))
        self.assertFalse(self.app.get("/api/capture?after=0")["on"])
        self.assertTrue(self.app.get("/api/packets")["types"])
        self.assertTrue(self.app.get("/api/history")["slot_s"])
        self.assertIsNone(self.app.post("/api/tune", {}))
        self.assertIsNone(self.app.get("/api/status")["tuning"].get("result"))
        self.assertIsNone(self.app.post("/api/tune", {"stop": True}))
        wait_for("the end of the tuning", 10, lambda: self.app.get("/api/status")["tuning"].get("result") == "stopped")

    def test_b_stop(self):
        self.broker.wait("sdr-meter-reader/status")
        start = time.monotonic()
        self.assertEqual(self.app.stop(), 0)
        self.assertLess(time.monotonic() - start, 5)
        self.assertEqual(self.broker.last("sdr-meter-reader/status"), "offline")

    def test_c_damaged_settings(self):
        (self.app.data / "settings.json").write_text("{damaged")
        self.app.start()
        self.assertEqual(self.app.get("/api/config")["meters"], [])
        self.assertEqual((self.app.data / "settings.json.damaged").read_text(), "{damaged")


class Orion(Case):
    settings = {"iq_rate": 3000000, "orion": True}

    def test_hears_it(self):
        meter = wait_for("the ORION meter", 15, lambda: self.app.heard().get(("ORION", 7654321)))
        self.assertEqual(meter["raw"], 45100)


class Europe(Case):
    signal = "europe"
    settings = {"region": "europe"}
    PLAIN, SECRET = "KAM-12345678-1B-07", "KAM-87654321-1B-07"

    def test_reads_meters(self):
        secret = wait_for("the encrypted meter", 15, lambda: self.app.heard().get(("M-Bus", self.SECRET)))
        self.assertEqual(secret["state"], "needs_key")
        meter = lambda i, **more: {"protocol": "M-Bus", "id": i, "name": i, "kind": "water", "unit": "m³", **more}
        self.assertIsNone(self.app.post("/api/config", {"mqtt_raw": True, "meters": [meter(self.PLAIN), meter(self.SECRET, key="000102030405060708090A0B0C0D0E0F")]}))
        self.assertEqual(self.broker.wait_json("sdr-meter-reader/meter/mbus_kam_12345678_1b_07", 15)["value"], 123.456)
        reading = self.broker.wait_json("sdr-meter-reader/meter/mbus_kam_87654321_1b_07", 15)
        self.assertEqual((reading["value"], reading["meter_id"]), (98.765, "87654321"))
        self.assertEqual(self.discovery("sensor", "mbus_kam_87654321_1b_07")["device"]["manufacturer"], "Kamstrup")
        self.assertTrue(self.broker.wait("sdr-meter-reader/raw/mbus_kam_87654321_1b_07", 15).startswith("1E442D2C"))
        meters = self.app.get("/api/config")["meters"]
        self.assertEqual([m["key_set"] for m in meters], [False, True])
        self.assertFalse(any("key" in m for m in meters))


class WithRtlSdr:
    """The same signals, but from an RTL-SDR. See fake_rtlsdr.c."""
    radio = "rtlsdr"

    @classmethod
    def start_app(cls, *options):
        cls.is_now("fine")
        return App(cls.folder / "data", *options, environment={"FAKE_RTLSDR": str(cls.folder), "LD_LIBRARY_PATH": str(ARGS.build / "fake")})

    @classmethod
    def is_now(cls, state):
        (cls.folder / "new").write_text(state)
        (cls.folder / "new").rename(cls.folder / "state")

    def calls(self):
        return (self.folder / "calls").read_text().split("\n")

    def receiver(self):
        return self.app.get("/api/status")["receiver"]

    def wait_state(self, state, seconds=10):
        wait_for(state, seconds, lambda: self.receiver()["state"] == state)


class RtlSdr(WithRtlSdr, Case):
    settings = {"receiver": "rtlsdr", "orion": True}

    def test_1_hears_meters(self):
        want = {("SCM", 12345678): 4452670, ("SCM+", 87001234): 73120, ("IDM", 55512345): 1029384, ("R900", 1550000001): 946730, ("ORION", 7654321): 45100}
        wait_for("all meters", 15, lambda: want.keys() <= self.app.heard().keys())
        heard = self.app.heard()
        self.assertEqual({k: heard[k]["raw"] for k in want}, want)
        receiver = wait_for("the statistics", 15, lambda: (r := self.receiver())["rate_percent"] and r)
        self.assertEqual((receiver["state"], receiver["device"], receiver["firmware"], receiver["bandwidth"]), ("Receiving", "RTL-SDR", "RTLSDRBlog Blog V3, R820T", 2400000))
        self.assertAlmostEqual(receiver["rate_percent"], 100, delta=5)
        self.assertAlmostEqual(receiver["rate_msps"], 2.4, delta=0.12)
        self.assertEqual(receiver["clip_percent"], 0)

    def test_2_settings(self):
        for wanted in ("set_sample_rate 2400000", "set_tuner_gain_mode 1", "set_agc_mode 0", "set_center_freq 912600000", "set_tuner_gain 434", "set_bias_tee 0"):
            self.assertIn(wanted, self.calls())
        self.assertIsNone(self.app.post("/api/config", {"gain": 21, "freq_hz": 915500000, "bias_tee": True}))
        wait_for("the new settings", 5, lambda: {"set_center_freq 915500000", "set_tuner_gain 496", "set_bias_tee 1"} <= set(self.calls()))
        self.assertIsNone(self.app.post("/api/config", {"gain": 0}))
        wait_for("the lowest gain", 5, lambda: "set_tuner_gain 0" in self.calls())
        self.assertIsNone(self.app.post("/api/config", {"gain": 18, "freq_hz": 912600000, "bias_tee": False}))
        self.assertEqual(self.calls().count("open"), 1, "it kept receiving")

    def test_3_tuning(self):
        """With the default settings for the Airspy, the steps would be too far apart."""
        self.assertIsNone(self.app.post("/api/tune", {}))
        tuning = self.app.get("/api/status")["tuning"]
        self.assertGreater(tuning["left_s"], 50 * 60)
        self.assertIsNone(self.app.post("/api/tune", {"stop": True}))

    def test_4_trouble(self):
        self.is_now("absent")
        self.wait_state("Waiting for RTL-SDR")
        self.assertFalse(self.receiver()["streaming"])
        self.is_now("hangs")
        self.wait_state("RTL-SDR is not responding; unplug it and plug it in again", 15)
        self.app.stop()
        self.is_now("busy")
        self.app.start()
        self.wait_state("Another app is using the RTL-SDR")
        self.app.stop()
        self.is_now("kept by Linux")
        self.app.start()
        self.wait_state("Another app is using the RTL-SDR")
        self.app.stop()
        self.is_now("absent")
        self.app.start()
        self.wait_state("Waiting for RTL-SDR")
        self.is_now("V4L")
        self.wait_state("Receiving")
        self.assertEqual(self.receiver()["firmware"], "RTLSDRBlog Blog V4L, R828S")
        self.is_now("silent")
        self.wait_state("RTL-SDR stopped sending; restarting")
        self.is_now("fine")
        self.wait_state("Receiving")
        wait_for("a meter", 10, lambda: self.app.heard())
        self.assertGreaterEqual(self.receiver()["restarts"], 1)

    def test_5_stop(self):
        start = time.monotonic()
        self.assertEqual(self.app.stop(), 0)
        self.assertLess(time.monotonic() - start, 5)
        self.assertEqual(self.calls()[-2:], ["close", ""])


class RtlSdrEurope(WithRtlSdr, Europe):
    settings = {"receiver": "rtlsdr", "region": "europe"}


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", type=pathlib.Path, required=True)
    ap.add_argument("--page", type=pathlib.Path, required=True)
    ARGS, rest = ap.parse_known_args()
    unittest.main(argv=["test_app.py", *rest], verbosity=2, failfast=True)
