#!/usr/bin/env python3
"""Lightweight Linux launcher for T5Jool."""

import csv
import ctypes
import ctypes.util
from datetime import datetime
import ipaddress
import json
import math
import os
from pathlib import Path
import re
import shlex
import shutil
import socket
import statistics
import subprocess
import tempfile
import threading
import time
import tkinter as tk
from tkinter import messagebox, ttk
from tkinter.scrolledtext import ScrolledText


ROOT = Path(__file__).resolve().parents[2]
GAME_DIRECTORY = Path.home() / "Games" / "BlackOps"
DXVK_DEFAULT = "/home/xnmasterxn/dxvk-native-master/usr"
BUILD_SCRIPT = ROOT / "tools/t5/build_linux.sh"
CONFIG_PATH = Path.home() / ".config" / "t5jool_launcher.json"
BENCHMARK_LOG = Path.home() / ".config" / "t5jool_benchmark.log"
EXECUTABLES = {
    "Zombies / Campaña": ROOT / "build-linux-sp/T5Jool",
    "Multijugador": ROOT / "build-linux-mp/T5Jool-MP",
}
NATIVE_RESOLUTION = "Nativa del juego (config.cfg)"
RESOLUTIONS = (
    NATIVE_RESOLUTION,
    "640x480",
    "800x600",
    "1024x768",
    "1280x720",
    "1366x768",
    "1600x900",
    "1920x1080",
)
FPS_LIMITS = ("60", "90", "120")
MP_MAPS = (
    "mp_nuked",
    "mp_firingrange",
    "mp_array",
    "mp_cairo",
    "mp_cosmodrome",
    "mp_cracked",
    "mp_crisis",
    "mp_duga",
    "mp_hanoi",
    "mp_havoc",
    "mp_mountain",
    "mp_radiation",
    "mp_russianbase",
    "mp_villa",
)
MP_GAME_TYPES = ("tdm", "dm", "dom", "dem", "sd", "ctf", "koth", "sab")
LAN_CONNECT_PORT = 3074
SPLIT_CONTROLLER_OPTIONS = {
    "1 (segundo mando)": "1",
    "0 (primer mando)": "0",
}
MEMORY_LIMITS = {
    "4.0G": ("4.0G", "3.5G"),
    "4.5G": ("4.5G", "4.0G"),
    "5.0G": ("5.0G", "4.5G"),
    "Sin límite": None,
}
GRAPHICS_QUALITIES = {
    "Bajo (Máxima fluidez)": (
        "+set", "r_aaSamples", "1",
        "+set", "r_picmip_manual", "1",
        "+set", "r_picmip", "2",
        "+set", "r_picmip_bump", "2",
        "+set", "r_picmip_spec", "2",
        "+set", "sm_enable", "0",
        "+set", "r_vsync", "0",
        "+set", "r_detail", "0",
        "+set", "fx_marks", "0",
    ),
    "Medio (Equilibrado)": (
        "+set", "r_aaSamples", "1",
        "+set", "r_picmip_manual", "1",
        "+set", "r_picmip", "1",
        "+set", "r_picmip_bump", "1",
        "+set", "r_picmip_spec", "1",
        "+set", "sm_enable", "0",
        "+set", "r_vsync", "0",
        "+set", "r_detail", "1",
        "+set", "fx_marks", "1",
    ),
    "Alto": (
        "+set", "r_aaSamples", "1",
        "+set", "r_picmip_manual", "1",
        "+set", "r_picmip", "0",
        "+set", "r_picmip_bump", "0",
        "+set", "r_picmip_spec", "0",
        "+set", "sm_enable", "1",
        "+set", "r_vsync", "0",
        "+set", "r_detail", "2",
        "+set", "fx_marks", "1",
    ),
    "Extra (Máximo)": (
        "+set", "r_aaSamples", "2",
        "+set", "r_picmip_manual", "1",
        "+set", "r_picmip", "0",
        "+set", "r_picmip_bump", "0",
        "+set", "r_picmip_spec", "0",
        "+set", "sm_enable", "1",
        "+set", "r_vsync", "0",
        "+set", "r_detail", "2",
        "+set", "fx_marks", "1",
    ),
    "Personalizada (dentro del juego)": (),
}
BENCHMARK_PROFILES = {
    "Bajo (Máxima fluidez)": GRAPHICS_QUALITIES["Bajo (Máxima fluidez)"],
    "Medio (Equilibrado)": GRAPHICS_QUALITIES["Medio (Equilibrado)"],
    "Alto": GRAPHICS_QUALITIES["Alto"],
}
BENCHMARK_TRIALS = (
    ("1920x1080", "Alto"),
    ("1920x1080", "Medio (Equilibrado)"),
    ("1366x768", "Alto"),
    ("1366x768", "Medio (Equilibrado)"),
    ("1280x720", "Alto"),
    ("1280x720", "Medio (Equilibrado)"),
    ("1280x720", "Bajo (Máxima fluidez)"),
)
BENCHMARK_STARTUP_SECONDS = 30
BENCHMARK_SAMPLE_SECONDS = 30
BENCHMARK_WINDOW_TIMEOUT_SECONDS = 90
BENCHMARK_MIN_AVERAGE_FPS = 45.0
BENCHMARK_QUALITY_RANK = {
    "Bajo (Máxima fluidez)": 1,
    "Medio (Equilibrado)": 2,
    "Alto": 3,
}
DXVK_OPTIONS = (
    "dxvk.numCompilerThreads = 2",
    "d3d9.maxFrameLatency = 1",
)
NO_MOD = "Ninguno"
DEFAULT_SETTINGS = {
    "mode": "Zombies / Campaña",
    "resolution": "1920x1080",
    "fps": "60",
    "fov": 95,
    "fullscreen": True,
    "mod": NO_MOD,
    "memory_limit": "4.5G",
    "graphics_quality": "Bajo (Máxima fluidez)",
    "connect": "",
    "mp_map": "mp_nuked",
    "mp_mode": "tdm",
    "split_screen": False,
    "splitguest_controller": "1 (segundo mando)",
}

BACKGROUND = "#111318"
PANEL = "#191d25"
PANEL_EDGE = "#2a303b"
FOREGROUND = "#e8eaf0"
MUTED = "#a0a6b3"
ACCENT = "#e24b3b"


class LauncherError(Exception):
    pass


class BenchmarkCleanupError(LauncherError):
    pass


VIRTUAL_INTERFACE_PREFIXES = (
    "br-",
    "docker",
    "lxc",
    "podman",
    "virbr",
    "veth",
    "vboxnet",
    "vmnet",
    "tun",
    "tap",
)
VIRTUAL_INTERFACE_ADDRESSES = {
    "172.16.0.2",
}
VIRTUAL_INTERFACE_NETWORKS = (
    ipaddress.IPv4Network("10.0.3.0/24"),
    ipaddress.IPv4Network("172.17.0.0/16"),
)


def _is_usable_lan_address(address, interface=None):
    try:
        parsed = ipaddress.IPv4Address(address)
    except ipaddress.AddressValueError:
        return False
    if (
        parsed.is_unspecified
        or parsed.is_loopback
        or parsed.is_link_local
        or parsed.is_multicast
        or parsed.is_reserved
        or str(parsed) in VIRTUAL_INTERFACE_ADDRESSES
        or any(parsed in network for network in VIRTUAL_INTERFACE_NETWORKS)
    ):
        return False
    if interface and (
        interface == "lo"
        or interface.startswith(VIRTUAL_INTERFACE_PREFIXES)
    ):
        return False
    return True


def detect_lan_ipv4():
    ip_command = shutil.which("ip")
    if ip_command:
        try:
            route = subprocess.run(
                [ip_command, "-4", "route", "get", "1.1.1.1"],
                check=False,
                capture_output=True,
                text=True,
                timeout=2,
            )
        except (OSError, subprocess.SubprocessError):
            route = None
        if route and route.returncode == 0:
            output = route.stdout.split()
            try:
                address = output[output.index("src") + 1]
                interface = output[output.index("dev") + 1]
            except (ValueError, IndexError):
                pass
            else:
                if _is_usable_lan_address(address, interface):
                    return address

    for destination in ("1.1.1.1", "192.168.1.1"):
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
                probe.settimeout(1)
                probe.connect((destination, 80))
                address = probe.getsockname()[0]
        except OSError:
            continue
        if _is_usable_lan_address(address):
            return address
    return None


def build_game_arguments(settings, executable, game_directory, host_lan=False):
    arguments = [
        str(executable),
        "+set",
        "fs_basepath",
        str(game_directory),
    ]
    if settings["resolution"] != NATIVE_RESOLUTION:
        arguments.extend(
            [
                "+set",
                "r_mode",
                settings["resolution"],
                "+set",
                "r_fullscreen",
                "1" if settings["fullscreen"] else "0",
            ]
        )
    arguments.extend(
        [
            "+set",
            "com_maxfps",
            settings["fps"],
            "+set",
            "cg_fov_default",
            str(settings["fov"]),
            *GRAPHICS_QUALITIES[settings["graphics_quality"]],
        ]
    )
    if settings["mod"] != NO_MOD:
        arguments.extend(["+set", "fs_game", "mods/" + settings["mod"]])
    if (
        not host_lan
        and settings.get("mode") == "Zombies / Campaña"
        and settings.get("split_screen", False)
    ):
        controller = SPLIT_CONTROLLER_OPTIONS[settings["splitguest_controller"]]
        arguments.extend(
            [
                "+set",
                "bo1_splitscreen",
                "1",
                "+set",
                "splitguest_view",
                "1",
                "+set",
                "gpad_enabled",
                "1",
                "+set",
                "splitguest_controller",
                controller,
            ]
        )
    if host_lan:
        arguments.extend(
            [
                "+set",
                "net_ip",
                settings["lan_ip"],
                "+set",
                "g_gametype",
                settings["mp_mode"],
                "+set",
                "sv_lanOnly",
                "1",
                "+set",
                "onlinegame",
                "0",
                "+set",
                "xblive_privatematch",
                "1",
                "+set",
                "systemlink",
                "1",
                "+map",
                settings["mp_map"],
            ]
        )
    elif settings["connect"]:
        arguments.extend(["+connect", settings["connect"]])
    return arguments


import ctypes, ctypes.util

_X_ERROR_HANDLER = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)(
    lambda display, event: 0
)


class X11DamageMonitor:
    """Measure window repaint activity without drawing an on-screen overlay."""

    def __init__(self):
        ctypes.CDLL(ctypes.util.find_library("X11")).XSetErrorHandler(_X_ERROR_HANDLER)
        x11_path = ctypes.util.find_library("X11")
        damage_path = ctypes.util.find_library("Xdamage")
        if not x11_path or not damage_path:
            raise LauncherError("No se encontraron las bibliotecas X11/XDamage para medir fotogramas.")
        self.x11 = ctypes.CDLL(x11_path)
        self.damage_library = ctypes.CDLL(damage_path)
        self._configure_x11()
        self.display = self.x11.XOpenDisplay(None)
        if not self.display:
            raise LauncherError("No se pudo abrir la pantalla X11 para el benchmark.")
        self.damage_event_base = ctypes.c_int()
        self.damage_error_base = ctypes.c_int()
        if not self.damage_library.XDamageQueryExtension(
            self.display, ctypes.byref(self.damage_event_base), ctypes.byref(self.damage_error_base)
        ):
            self.close()
            raise LauncherError("La extensión XDamage no está disponible en esta sesión gráfica.")
        self.cardinal_atom = self.x11.XInternAtom(self.display, b"CARDINAL", 0)
        self.pid_atom = self.x11.XInternAtom(self.display, b"_NET_WM_PID", 0)

    def _configure_x11(self):
        display = ctypes.c_void_p
        window = ctypes.c_ulong
        self.x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        self.x11.XOpenDisplay.restype = display
        self.x11.XCloseDisplay.argtypes = [display]
        self.x11.XCloseDisplay.restype = ctypes.c_int
        self.x11.XDefaultRootWindow.argtypes = [display]
        self.x11.XDefaultRootWindow.restype = window
        self.x11.XQueryTree.argtypes = [
            display,
            window,
            ctypes.POINTER(window),
            ctypes.POINTER(window),
            ctypes.POINTER(ctypes.POINTER(window)),
            ctypes.POINTER(ctypes.c_uint),
        ]
        self.x11.XQueryTree.restype = ctypes.c_int
        self.x11.XFetchName.argtypes = [display, window, ctypes.POINTER(ctypes.c_char_p)]
        self.x11.XFetchName.restype = ctypes.c_int
        self.x11.XGetWindowProperty.argtypes = [
            display,
            window,
            ctypes.c_ulong,
            ctypes.c_long,
            ctypes.c_long,
            ctypes.c_int,
            ctypes.c_ulong,
            ctypes.POINTER(ctypes.c_ulong),
            ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_ulong),
            ctypes.POINTER(ctypes.c_ulong),
            ctypes.POINTER(ctypes.c_void_p),
        ]
        self.x11.XGetWindowProperty.restype = ctypes.c_int
        self.x11.XFree.argtypes = [ctypes.c_void_p]
        self.x11.XFree.restype = ctypes.c_int
        self.x11.XInternAtom.argtypes = [display, ctypes.c_char_p, ctypes.c_int]
        self.x11.XInternAtom.restype = ctypes.c_ulong
        self.x11.XSendEvent.argtypes = [
            display,
            window,
            ctypes.c_int,
            ctypes.c_long,
            ctypes.c_void_p,
        ]
        self.x11.XSendEvent.restype = ctypes.c_int
        self.x11.XFlush.argtypes = [display]
        self.x11.XPending.argtypes = [display]
        self.x11.XPending.restype = ctypes.c_int
        self.x11.XNextEvent.argtypes = [display, ctypes.c_void_p]
        self.x11.XSync.argtypes = [display, ctypes.c_int]
        self.x11.XSync.restype = ctypes.c_int
        self.damage_library.XDamageQueryExtension.argtypes = [
            display,
            ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_int),
        ]
        self.damage_library.XDamageQueryExtension.restype = ctypes.c_int
        self.damage_library.XDamageCreate.argtypes = [display, window, ctypes.c_int]
        self.damage_library.XDamageCreate.restype = ctypes.c_ulong
        self.damage_library.XDamageDestroy.argtypes = [display, ctypes.c_ulong]
        self.damage_library.XDamageSubtract.argtypes = [
            display,
            ctypes.c_ulong,
            ctypes.c_ulong,
            ctypes.c_ulong,
        ]

    def close(self):
        if getattr(self, "display", None):
            self.x11.XCloseDisplay(self.display)
            self.display = None

    def windows(self):
        root = self.x11.XDefaultRootWindow(self.display)
        found = []
        stack = [(root, 0)]
        while stack:
            parent, depth = stack.pop()
            if depth >= 5:
                continue
            root_return = ctypes.c_ulong()
            parent_return = ctypes.c_ulong()
            children = ctypes.POINTER(ctypes.c_ulong)()
            child_count = ctypes.c_uint()
            if not self.x11.XQueryTree(
                self.display,
                parent,
                ctypes.byref(root_return),
                ctypes.byref(parent_return),
                ctypes.byref(children),
                ctypes.byref(child_count),
            ):
                continue
            for child in children[: child_count.value] if children else ():
                title_ptr = ctypes.c_char_p()
                title = ""
                if self.x11.XFetchName(self.display, child, ctypes.byref(title_ptr)) and title_ptr.value:
                    title = title_ptr.value.decode("utf-8", errors="replace")
                    self.x11.XFree(ctypes.cast(title_ptr, ctypes.c_void_p))
                pid = self._window_pid(child)
                if title:
                    found.append((child, pid, title))
                stack.append((child, depth + 1))
            if children:
                self.x11.XFree(ctypes.cast(children, ctypes.c_void_p))
        return found

    def _window_pid(self, window):
        actual_type = ctypes.c_ulong()
        actual_format = ctypes.c_int()
        item_count = ctypes.c_ulong()
        bytes_after = ctypes.c_ulong()
        data = ctypes.c_void_p()
        status = self.x11.XGetWindowProperty(
            self.display,
            window,
            self.pid_atom,
            0,
            1,
            0,
            self.cardinal_atom,
            ctypes.byref(actual_type),
            ctypes.byref(actual_format),
            ctypes.byref(item_count),
            ctypes.byref(bytes_after),
            ctypes.byref(data),
        )
        pid = 0
        if status == 0 and data and actual_format.value == 32 and item_count.value:
            pid = ctypes.cast(data, ctypes.POINTER(ctypes.c_ulong))[0]
        if data:
            self.x11.XFree(data)
        return pid

    def find_game_window(self, unit_name=None):
        matches = []
        titled_matches = []
        for window, pid, title in self.windows():
            if "t5jool" in title.lower() and title != "T5Jool - Linux" and pid != os.getpid():
                titled_matches.append(window)
            if unit_name:
                if not pid:
                    continue
                try:
                    cgroups = Path(f"/proc/{pid}/cgroup").read_text(encoding="utf-8")
                except OSError:
                    continue
                if unit_name not in cgroups:
                    continue
            elif "t5jool" not in title.lower():
                continue
            matches.append(window)
        if len(matches) == 1:
            return matches[0]
        if unit_name and not matches and len(titled_matches) == 1:
            return titled_matches[0]
        return None

    def request_close(self, window):
        class ClientMessage(ctypes.Structure):
            _fields_ = [
                ("type", ctypes.c_int),
                ("serial", ctypes.c_ulong),
                ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p),
                ("window", ctypes.c_ulong),
                ("message_type", ctypes.c_ulong),
                ("format", ctypes.c_int),
                ("data", ctypes.c_long * 5),
            ]

        class XEvent(ctypes.Union):
            _fields_ = [("type", ctypes.c_int), ("client", ClientMessage), ("pad", ctypes.c_long * 24)]

        protocols = self.x11.XInternAtom(self.display, b"WM_PROTOCOLS", 0)
        delete_window = self.x11.XInternAtom(self.display, b"WM_DELETE_WINDOW", 0)
        event = XEvent()
        event.client = ClientMessage(
            33, 0, 1, self.display, window, protocols, 32, (ctypes.c_long * 5)(delete_window, 0, 0, 0, 0)
        )
        self.x11.XSendEvent(self.display, window, 0, 0, ctypes.byref(event))
        self.x11.XFlush(self.display)

    def measure_damage_rate(self, window, duration):
        damage = self.damage_library.XDamageCreate(self.display, window, 3)
        if not damage:
            raise LauncherError("XDamage no pudo observar la ventana del juego.")
        self.x11.XSync(self.display, 0)
        event = ctypes.create_string_buffer(192)
        while self.x11.XPending(self.display):
            self.x11.XNextEvent(self.display, event)
        self.damage_library.XDamageSubtract(self.display, damage, 0, 0)
        buckets = [0] * duration
        started = time.monotonic()
        try:
            while time.monotonic() - started < duration:
                while self.x11.XPending(self.display):
                    self.x11.XNextEvent(self.display, event)
                    event_type = ctypes.cast(event, ctypes.POINTER(ctypes.c_int))[0]
                    if event_type == self.damage_event_base.value:
                        damage_id = ctypes.cast(
                            ctypes.byref(event, 40), ctypes.POINTER(ctypes.c_ulong)
                        )[0]
                        if damage_id == damage:
                            elapsed = min(duration - 1, int(time.monotonic() - started))
                            buckets[elapsed] += 1
                            self.damage_library.XDamageSubtract(self.display, damage, 0, 0)
                time.sleep(0.002)
        finally:
            self.damage_library.XDamageDestroy(self.display, damage)
        average = sum(buckets) / duration
        minimum = min(buckets)
        return average, float(minimum), sum(buckets)


def parse_resolution(value):
    if value == NATIVE_RESOLUTION:
        return None
    match = re.fullmatch(r"([1-9]\d{2,4})x([1-9]\d{2,4})", value.strip())
    if not match:
        raise LauncherError("La resolución debe tener el formato ancho x alto, por ejemplo 1920x1080.")
    width, height = (int(part) for part in match.groups())
    if width > 16384 or height > 16384:
        raise LauncherError("La resolución supera el límite admitido de 16384x16384.")
    return width, height


def running_game_processes():
    found = []
    for proc in Path("/proc").iterdir():
        if not proc.name.isdigit():
            continue
        try:
            exe = os.readlink(proc / "exe")
        except OSError:
            continue
        name = Path(exe.removesuffix(" (deleted)")).name
        if name in {"T5Jool", "T5Jool-MP"}:
            found.append((name, int(proc.name)))
    return found


def recommend_benchmark_result(results):
    eligible = []
    for result in results:
        try:
            resolution = parse_resolution(result["resolution"])
            average_fps = float(result["average_fps"])
            quality_rank = BENCHMARK_QUALITY_RANK[result["profile"]]
        except (KeyError, TypeError, ValueError, LauncherError):
            continue
        if resolution is None or not math.isfinite(average_fps) or average_fps < BENCHMARK_MIN_AVERAGE_FPS:
            continue
        width, height = resolution
        eligible.append(
            ((width * height, quality_rank, average_fps), result)
        )
    return max(eligible, key=lambda candidate: candidate[0])[1] if eligible else None


def load_settings():
    settings = DEFAULT_SETTINGS.copy()
    warnings = []
    try:
        with CONFIG_PATH.open("r", encoding="utf-8") as config_file:
            saved = json.load(config_file)
    except FileNotFoundError:
        return settings, None
    except (OSError, json.JSONDecodeError) as exc:
        return settings, f"No se pudo leer la configuración guardada: {exc}"

    if not isinstance(saved, dict):
        return settings, "La configuración guardada no tiene un formato válido; se usarán los valores predeterminados."

    for key in (
        "mode",
        "resolution",
        "fps",
        "memory_limit",
        "graphics_quality",
        "mp_map",
        "mp_mode",
        "splitguest_controller",
    ):
        value = saved.get(key)
        choices = {
            "mode": EXECUTABLES,
            "resolution": RESOLUTIONS,
            "fps": FPS_LIMITS,
            "memory_limit": MEMORY_LIMITS,
            "graphics_quality": GRAPHICS_QUALITIES,
            "mp_map": MP_MAPS,
            "mp_mode": MP_GAME_TYPES,
            "splitguest_controller": SPLIT_CONTROLLER_OPTIONS,
        }[key]
        valid_resolution = key == "resolution" and isinstance(value, str)
        if valid_resolution:
            try:
                parse_resolution(value)
            except LauncherError:
                valid_resolution = False
        if isinstance(value, str) and (value in choices or valid_resolution):
            settings[key] = value
        elif key in saved:
            warnings.append(f"Se ignoró el valor inválido de «{key}» en la configuración.")

    try:
        fov = int(saved.get("fov", settings["fov"]))
        if 80 <= fov <= 110:
            settings["fov"] = fov
        elif "fov" in saved:
            warnings.append("Se ignoró el FOV inválido de la configuración.")
    except (TypeError, ValueError):
        if "fov" in saved:
            warnings.append("Se ignoró el FOV inválido de la configuración.")

    if isinstance(saved.get("fullscreen"), bool):
        settings["fullscreen"] = saved["fullscreen"]
    elif "fullscreen" in saved:
        warnings.append("Se ignoró el valor inválido de «fullscreen» en la configuración.")
    if isinstance(saved.get("split_screen"), bool):
        settings["split_screen"] = saved["split_screen"]
    elif "split_screen" in saved:
        warnings.append("Se ignoró el valor inválido de «split_screen» en la configuración.")
    if isinstance(saved.get("mod"), str):
        settings["mod"] = saved["mod"]
    elif "mod" in saved:
        warnings.append("Se ignoró el mod inválido de la configuración.")
    try:
        settings["connect"] = validate_connect_target(saved.get("connect", ""))
    except (LauncherError, AttributeError) as exc:
        settings["connect"] = ""
        warnings.append(f"Se ignoró la dirección LAN inválida guardada: {exc}")
    return settings, " ".join(warnings) if warnings else None


def save_settings(settings):
    CONFIG_PATH.parent.mkdir(parents=True, exist_ok=True)
    temporary_path = None
    try:
        with tempfile.NamedTemporaryFile(
            "w",
            encoding="utf-8",
            dir=CONFIG_PATH.parent,
            prefix=CONFIG_PATH.name + ".",
            suffix=".tmp",
            delete=False,
        ) as config_file:
            temporary_path = Path(config_file.name)
            json.dump(settings, config_file, indent=2, ensure_ascii=False)
            config_file.write("\n")
        os.chmod(temporary_path, 0o600)
        os.replace(temporary_path, CONFIG_PATH)
    except OSError:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)
        raise


def ensure_game_directory(log):
    if not GAME_DIRECTORY.is_dir():
        raise LauncherError(
            f"No se encontró la carpeta del juego: {GAME_DIRECTORY}\n"
            "Copia o enlaza los archivos del juego a ~/Games/BlackOps."
        )
    log(f"Usando carpeta del juego: {GAME_DIRECTORY}")
    return GAME_DIRECTORY


def ensure_dxvk_config(game_directory, log):
    config_path = game_directory / "dxvk.conf"
    try:
        existing = config_path.read_text(encoding="utf-8") if config_path.exists() else ""
        lines = existing.splitlines()
        for option in DXVK_OPTIONS:
            key = option.partition("=")[0].strip()
            lines = [line for line in lines if line.partition("=")[0].strip() != key]
        lines.extend(DXVK_OPTIONS)
        config_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    except OSError as exc:
        raise LauncherError(f"No se pudo crear o actualizar {config_path}: {exc}") from exc
    log(f"DXVK: configuración guardada en {config_path}")


def validate_connect_target(value):
    value = value.strip()
    if not value:
        return ""
    host, separator, port = value.partition(":")
    try:
        ipaddress.IPv4Address(host)
    except ipaddress.AddressValueError as exc:
        raise LauncherError("La conexión directa debe ser una dirección IPv4 válida.") from exc
    if separator and (not port.isdigit() or not 1 <= int(port) <= 65535):
        raise LauncherError("El puerto de conexión debe estar entre 1 y 65535.")
    return value


def run_command(command, cwd, env, log):
    log("$ " + shlex.join(command))
    with subprocess.Popen(
        command,
        cwd=str(cwd),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    ) as process:
        if process.stdout:
            for line in process.stdout:
                log(line.rstrip())
        return_code = process.wait()
    if return_code:
        raise LauncherError(f"El comando terminó con código {return_code}.")


class T5JoolLauncher:
    def __init__(self, root):
        self.root = root
        self.busy = False
        self.settings, warning = load_settings()
        self.startup_warnings = [warning] if warning else []
        self.mode = tk.StringVar(value=self.settings["mode"])
        self.resolution = tk.StringVar(value=self.settings["resolution"])
        self.fullscreen = tk.BooleanVar(value=self.settings["fullscreen"])
        self.fps = tk.StringVar(value=self.settings["fps"])
        self.fov = tk.StringVar(value=str(self.settings["fov"]))
        self.mod = tk.StringVar(value=self.settings["mod"])
        self.memory_limit = tk.StringVar(value=self.settings["memory_limit"])
        self.graphics_quality = tk.StringVar(value=self.settings["graphics_quality"])
        self.connect = tk.StringVar(value=self.settings["connect"])
        self.mp_map = tk.StringVar(value=self.settings["mp_map"])
        self.mp_mode = tk.StringVar(value=self.settings["mp_mode"])
        self.split_screen = tk.BooleanVar(value=self.settings["split_screen"])
        self.splitguest_controller = tk.StringVar(
            value=self.settings["splitguest_controller"]
        )
        self.lan_ip = detect_lan_ipv4()
        self.lan_connection_text = tk.StringVar()
        self.status = tk.StringVar(value="Listo")
        self.game_directory_status = tk.StringVar(value=str(GAME_DIRECTORY))
        self.mod_values = [NO_MOD]
        self.save_callback = None
        self.last_save_error = None
        self.logo_image = None
        self._refresh_game_directory_status()

        self.configure_style()
        self.build_ui()
        for variable in (
            self.mode,
            self.resolution,
            self.fullscreen,
            self.fps,
            self.fov,
            self.mod,
            self.memory_limit,
            self.graphics_quality,
            self.connect,
            self.mp_map,
            self.mp_mode,
            self.split_screen,
            self.splitguest_controller,
        ):
            variable.trace_add("write", self.schedule_save)
        self._update_lan_connection_text()
        if GAME_DIRECTORY.is_dir():
            self.refresh_mods(GAME_DIRECTORY)
        for warning in self.startup_warnings:
            self.append_log("AVISO: " + warning)
        if not GAME_DIRECTORY.is_dir():
            self.append_log(
                f"Carpeta del juego no encontrada: {GAME_DIRECTORY}. "
                "La partición NTFS ya no se monta automáticamente."
            )
        if not self.lan_ip:
            self.append_log("AVISO: no se pudo detectar una IPv4 LAN utilizable.")
        self.root.protocol("WM_DELETE_WINDOW", self.close)

    def _refresh_game_directory_status(self):
        state = "DISPONIBLE" if GAME_DIRECTORY.is_dir() else "NO ENCONTRADA"
        self.game_directory_status.set(f"{state}  ·  {GAME_DIRECTORY}")

    def _update_lan_connection_text(self):
        if self.lan_ip:
            self.lan_connection_text.set(
                f"IP LAN: {self.lan_ip}   ·   Android: +connect {self.lan_ip}:{LAN_CONNECT_PORT}"
            )
        else:
            self.lan_connection_text.set("IP LAN: no detectada")

    def refresh_lan_ip(self):
        self.lan_ip = detect_lan_ipv4()
        self._update_lan_connection_text()
        if self.lan_ip:
            self.append_log(f"IP LAN detectada: {self.lan_ip}")
        else:
            self.append_log("AVISO: no se pudo detectar una IPv4 LAN utilizable.")

    def copy_lan_connect_command(self):
        if not self.lan_ip:
            messagebox.showerror(
                "IP LAN no disponible",
                "No se detectó una dirección IPv4 LAN. Comprueba tu conexión y pulsa «Detectar IP».",
                parent=self.root,
            )
            return
        command = f"+connect {self.lan_ip}:{LAN_CONNECT_PORT}"
        self.root.clipboard_clear()
        self.root.clipboard_append(command)
        self.append_log(f"Copiado para Android: {command}")

    def configure_style(self):
        self.root.title("T5Jool - Linux")
        self.root.geometry("850x940")
        self.root.minsize(740, 800)
        self.root.configure(bg=BACKGROUND)

        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure(".", background=BACKGROUND, foreground=FOREGROUND)
        style.configure("TFrame", background=BACKGROUND)
        style.configure("Card.TFrame", background=PANEL)
        style.configure("TLabel", background=PANEL, foreground=FOREGROUND)
        style.configure("Muted.TLabel", background=PANEL, foreground=MUTED)
        style.configure("HeaderTitle.TLabel", background=BACKGROUND, foreground=FOREGROUND, font=("TkDefaultFont", 22, "bold"))
        style.configure("HeaderSub.TLabel", background=BACKGROUND, foreground=MUTED)
        style.configure("TRadiobutton", background=PANEL, foreground=FOREGROUND, padding=4)
        style.map("TRadiobutton", background=[("active", PANEL)], foreground=[("disabled", MUTED)])
        style.configure("TCheckbutton", background=PANEL, foreground=FOREGROUND, padding=4)
        style.map("TCheckbutton", background=[("active", PANEL)], foreground=[("disabled", MUTED)])
        style.configure("TCombobox", fieldbackground="#242a34", foreground=FOREGROUND, padding=5)
        style.map("TCombobox", fieldbackground=[("readonly", "#242a34")], foreground=[("readonly", FOREGROUND)])
        style.configure("TEntry", fieldbackground="#242a34", foreground=FOREGROUND, padding=6)
        style.configure("T5.TButton", background="#292f3a", foreground=FOREGROUND, padding=(12, 9), borderwidth=0)
        style.map(
            "T5.TButton",
            background=[("disabled", "#20242b"), ("active", "#394250")],
            foreground=[("disabled", "#747b87")],
        )
        style.configure("T5Hover.TButton", background="#394250", foreground="#ffffff", padding=(12, 9), borderwidth=0)
        style.configure(
            "Accent.TButton",
            background=ACCENT,
            foreground="#ffffff",
            padding=(16, 10),
            borderwidth=0,
        )
        style.map("Accent.TButton", background=[("disabled", "#74332f"), ("active", "#f05a49")])
        style.configure("AccentHover.TButton", background="#f05a49", foreground="#ffffff", padding=(16, 10), borderwidth=0)

    def build_ui(self):
        outer = ttk.Frame(self.root, padding=(24, 20))
        outer.pack(fill="both", expand=True)
        header = tk.Frame(outer, bg=BACKGROUND)
        header.pack(fill="x", pady=(0, 18))
        self._load_logo()
        if self.logo_image:
            tk.Label(header, image=self.logo_image, bg=BACKGROUND).pack(side="left", padx=(0, 16))
        title_block = tk.Frame(header, bg=BACKGROUND)
        title_block.pack(side="left", fill="y", expand=True)
        ttk.Label(title_block, text="T5JOOL", style="HeaderTitle.TLabel").pack(anchor="w", pady=(4, 2))
        ttk.Label(
            title_block,
            text="BLACK OPS  ·  LANZADOR NATIVO PARA LINUX",
            style="HeaderSub.TLabel",
        ).pack(anchor="w")
        tk.Label(header, text="TACTICAL\nCONFIGURATION", bg=BACKGROUND, fg=ACCENT, justify="right",
                 font=("TkFixedFont", 9, "bold")).pack(side="right", padx=(8, 2))

        mount_card = self._card(outer)
        mount_card.pack(fill="x", pady=(0, 12))
        tk.Label(mount_card, textvariable=self.game_directory_status, bg=PANEL, fg=MUTED, anchor="w",
                 font=("TkFixedFont", 9)).pack(fill="x", padx=14, pady=10)

        mode_panel = self._card(outer, "MODO DE JUEGO")
        mode_panel.pack(fill="x", pady=(0, 12))
        for column, value in enumerate(EXECUTABLES):
            ttk.Radiobutton(
                mode_panel, text=value, value=value, variable=self.mode
            ).grid(row=1, column=column, sticky="w", padx=(14, 28), pady=(2, 12))
        mode_panel.columnconfigure(1, weight=1)

        options = self._card(outer, "CONFIGURACIÓN")
        options.pack(fill="x", pady=(0, 12))
        for column, weight in enumerate((0, 1, 0, 1)):
            options.columnconfigure(column, weight=weight)
        ttk.Label(options, text="Resolución").grid(row=1, column=0, sticky="w", padx=(14, 8), pady=8)
        ttk.Combobox(
            options,
            textvariable=self.resolution,
            values=RESOLUTIONS,
            state="normal",
            width=16,
        ).grid(row=1, column=1, sticky="ew", padx=(0, 20), pady=8)

        ttk.Label(options, text="Límite de FPS").grid(row=1, column=2, sticky="w", padx=(8, 8), pady=8)
        ttk.Combobox(
            options,
            textvariable=self.fps,
            values=FPS_LIMITS,
            state="readonly",
            width=8,
        ).grid(row=1, column=3, sticky="ew", padx=(0, 14), pady=8)

        ttk.Label(options, text="FOV").grid(row=2, column=0, sticky="w", padx=(14, 8), pady=8)
        tk.Spinbox(
            options,
            from_=80,
            to=110,
            textvariable=self.fov,
            width=10,
            bg="#242a34",
            fg=FOREGROUND,
            insertbackground=FOREGROUND,
            buttonbackground="#303744",
            relief="flat",
        ).grid(row=2, column=1, sticky="w", padx=(0, 20), pady=8)
        ttk.Checkbutton(
            options, text="Pantalla completa", variable=self.fullscreen
        ).grid(row=2, column=2, columnspan=2, sticky="w", padx=(8, 0), pady=8)

        ttk.Label(options, text="Mod").grid(row=3, column=0, sticky="w", padx=(14, 8), pady=8)
        self.mod_picker = ttk.Combobox(
            options, textvariable=self.mod, values=self.mod_values, state="readonly"
        )
        self.mod_picker.grid(row=3, column=1, sticky="ew", padx=(0, 20), pady=8)
        ttk.Label(options, text="Límite de RAM").grid(row=3, column=2, sticky="w", padx=(8, 8), pady=8)
        ttk.Combobox(
            options,
            textvariable=self.memory_limit,
            values=tuple(MEMORY_LIMITS),
            state="readonly",
        ).grid(row=3, column=3, sticky="ew", padx=(0, 14), pady=8)

        ttk.Label(options, text="Calidad gráfica").grid(row=4, column=0, sticky="w", padx=(14, 8), pady=8)
        ttk.Combobox(
            options,
            textvariable=self.graphics_quality,
            values=tuple(GRAPHICS_QUALITIES),
            state="readonly",
        ).grid(row=4, column=1, columnspan=3, sticky="ew", padx=(0, 14), pady=8)

        ttk.Label(options, text="Conexión directa LAN  ·  IPv4 o IPv4:puerto").grid(
            row=5, column=0, columnspan=4, sticky="w", padx=14, pady=(10, 4)
        )
        ttk.Entry(options, textvariable=self.connect).grid(
            row=6, column=0, columnspan=4, sticky="ew", padx=14, pady=(0, 14)
        )

        ttk.Checkbutton(
            options,
            text="Pantalla dividida en Zombies (2 mandos)",
            variable=self.split_screen,
        ).grid(row=7, column=0, columnspan=2, sticky="w", padx=14, pady=(0, 12))
        ttk.Combobox(
            options,
            textvariable=self.splitguest_controller,
            values=tuple(SPLIT_CONTROLLER_OPTIONS),
            state="readonly",
            width=22,
        ).grid(row=7, column=2, columnspan=2, sticky="e", padx=14, pady=(0, 12))

        lan_panel = self._card(outer, "MULTIJUGADOR LAN")
        lan_panel.pack(fill="x", pady=(0, 12))
        ttk.Label(lan_panel, text="Mapa MP").grid(
            row=1, column=0, sticky="w", padx=(14, 8), pady=8
        )
        ttk.Combobox(
            lan_panel,
            textvariable=self.mp_map,
            values=MP_MAPS,
            state="readonly",
            width=22,
        ).grid(row=1, column=1, sticky="ew", padx=(0, 18), pady=8)
        ttk.Label(lan_panel, text="Modo MP").grid(
            row=1, column=2, sticky="w", padx=(8, 8), pady=8
        )
        ttk.Combobox(
            lan_panel,
            textvariable=self.mp_mode,
            values=MP_GAME_TYPES,
            state="readonly",
            width=10,
        ).grid(row=1, column=3, sticky="ew", padx=(0, 14), pady=8)
        lan_panel.columnconfigure(1, weight=1)
        lan_panel.columnconfigure(3, weight=1)
        ttk.Label(
            lan_panel,
            textvariable=self.lan_connection_text,
            style="Muted.TLabel",
        ).grid(row=2, column=0, columnspan=2, sticky="w", padx=14, pady=(4, 12))
        lan_actions = tk.Frame(lan_panel, bg=PANEL)
        lan_actions.grid(row=2, column=2, columnspan=2, sticky="e", padx=14, pady=(4, 12))
        self.refresh_lan_button = ttk.Button(
            lan_actions,
            text="Detectar IP",
            style="T5.TButton",
            command=self.refresh_lan_ip,
        )
        self.refresh_lan_button.pack(side="left", padx=(0, 8))
        self.copy_lan_button = ttk.Button(
            lan_actions,
            text="Copiar +connect",
            style="T5.TButton",
            command=self.copy_lan_connect_command,
        )
        self.copy_lan_button.pack(side="left")
        self.host_lan_button = ttk.Button(
            lan_panel,
            text="Hostear Multijugador LAN",
            style="Accent.TButton",
            command=self.host_multiplayer_lan,
        )
        self.host_lan_button.grid(
            row=3, column=0, columnspan=4, sticky="ew", padx=14, pady=(0, 14)
        )

        actions = tk.Frame(outer, bg=BACKGROUND)
        actions.pack(fill="x", pady=(2, 12))
        self.launch_button = ttk.Button(
            actions,
            text="▶  INICIAR JUEGO",
            style="Accent.TButton",
            command=self.launch_game,
        )
        self.launch_button.pack(side="left")
        self.update_button = ttk.Button(
            actions,
            text="Actualizar y recompilar",
            style="T5.TButton",
            command=self.update_and_build,
        )
        self.update_button.pack(side="left", padx=(10, 0))
        self.open_folder_button = ttk.Button(
            actions,
            text="Abrir carpeta del juego",
            style="T5.TButton",
            command=self.open_game_folder,
        )
        self.open_folder_button.pack(side="left", padx=(10, 0))
        ttk.Label(actions, textvariable=self.status, style="HeaderSub.TLabel").pack(side="right", padx=4)
        benchmark_actions = tk.Frame(outer, bg=BACKGROUND)
        benchmark_actions.pack(fill="x", pady=(0, 12))
        self.benchmark_button = ttk.Button(
            benchmark_actions,
            text="Calibrar gráficos automáticamente (45–60 FPS)",
            style="T5.TButton",
            command=self.calibrate_graphics,
        )
        self.benchmark_button.pack(side="left")
        self._bind_hover(self.launch_button, "Accent.TButton", "AccentHover.TButton")
        self._bind_hover(self.update_button, "T5.TButton", "T5Hover.TButton")
        self._bind_hover(self.open_folder_button, "T5.TButton", "T5Hover.TButton")
        self._bind_hover(self.benchmark_button, "T5.TButton", "T5Hover.TButton")
        self._bind_hover(self.refresh_lan_button, "T5.TButton", "T5Hover.TButton")
        self._bind_hover(self.copy_lan_button, "T5.TButton", "T5Hover.TButton")
        self._bind_hover(self.host_lan_button, "Accent.TButton", "AccentHover.TButton")

        log_panel = self._card(outer)
        log_panel.pack(fill="both", expand=True)
        log_header = tk.Frame(log_panel, bg=PANEL)
        log_header.pack(fill="x", padx=12, pady=(8, 6))
        tk.Label(log_header, text="CONSOLA DE PROCESOS", bg=PANEL, fg=FOREGROUND,
                 font=("TkDefaultFont", 9, "bold")).pack(side="left")
        self.clear_log_button = ttk.Button(
            log_header, text="Limpiar consola", style="T5.TButton", command=self.clear_console
        )
        self.clear_log_button.pack(side="right")
        self._bind_hover(self.clear_log_button, "T5.TButton", "T5Hover.TButton")
        self.output = ScrolledText(
            log_panel,
            height=10,
            bg="#0b0d11",
            fg=FOREGROUND,
            insertbackground=FOREGROUND,
            relief="flat",
            font=("TkFixedFont", 9),
            wrap="word",
            state="disabled",
            padx=10,
            pady=8,
            highlightthickness=1,
            highlightbackground=PANEL_EDGE,
            highlightcolor=ACCENT,
        )
        self.output.pack(fill="both", expand=True, padx=10, pady=(0, 10))

    def _card(self, parent, title=None):
        card = tk.Frame(
            parent,
            bg=PANEL,
            highlightthickness=1,
            highlightbackground=PANEL_EDGE,
            highlightcolor=PANEL_EDGE,
        )
        if title:
            tk.Label(card, text=title, bg=PANEL, fg=ACCENT, anchor="w",
                     font=("TkDefaultFont", 9, "bold")).grid(
                row=0, column=0, columnspan=4, sticky="ew", padx=14, pady=(11, 3)
            )
        return card

    def _load_logo(self):
        for candidate in (
            ROOT / "docs/assets/logo.png",
            ROOT / "android/app/src/main/res/mipmap-xxxhdpi/ic_launcher.png",
        ):
            if candidate.is_file():
                try:
                    image = tk.PhotoImage(file=str(candidate))
                except tk.TclError:
                    continue
                max_dimension = 68
                factor = max(
                    1,
                    (image.width() + max_dimension - 1) // max_dimension,
                    (image.height() + max_dimension - 1) // max_dimension,
                )
                if factor > 1:
                    image = image.subsample(factor, factor)
                self.logo_image = image
                return

    @staticmethod
    def _bind_hover(button, normal_style, hover_style):
        button.bind("<Enter>", lambda _event: button.configure(style=hover_style))
        button.bind("<Leave>", lambda _event: button.configure(style=normal_style))

    def refresh_mods(self, game_directory):
        mods_directory = game_directory / "mods"
        mods = [NO_MOD]
        if mods_directory.is_dir():
            try:
                mods.extend(
                    sorted(
                        entry.name
                        for entry in mods_directory.iterdir()
                        if entry.is_dir() and (entry / "mod.ff").is_file()
                    )
                )
            except OSError as exc:
                self.append_log(f"AVISO: no se pudo leer la carpeta de mods: {exc}")
        selected = self.mod.get()
        if selected != NO_MOD and selected not in mods:
            mods.append(selected)
        self.mod_values = mods
        if hasattr(self, "mod_picker"):
            self.mod_picker.configure(values=mods)

    def schedule_save(self, *_args):
        if self.save_callback is not None:
            self.root.after_cancel(self.save_callback)
        self.save_callback = self.root.after(450, self.save_scheduled_settings)

    def save_scheduled_settings(self):
        self.save_callback = None
        self.save_current_settings()

    def current_settings(self):
        try:
            fov = int(self.fov.get())
        except ValueError:
            fov = DEFAULT_SETTINGS["fov"]
        return {
            "mode": self.mode.get(),
            "resolution": self.resolution.get(),
            "fps": self.fps.get(),
            "fov": min(110, max(80, fov)),
            "fullscreen": self.fullscreen.get(),
            "mod": self.mod.get(),
            "memory_limit": self.memory_limit.get(),
            "graphics_quality": self.graphics_quality.get(),
            "connect": self.connect.get().strip(),
            "mp_map": self.mp_map.get(),
            "mp_mode": self.mp_mode.get(),
            "split_screen": self.split_screen.get(),
            "splitguest_controller": self.splitguest_controller.get(),
        }

    def save_current_settings(self):
        if self.save_callback is not None:
            self.root.after_cancel(self.save_callback)
            self.save_callback = None
        try:
            self.settings = self.current_settings()
            save_settings(self.settings)
            self.last_save_error = None
            return True
        except OSError as exc:
            message = f"No se pudo guardar {CONFIG_PATH}: {exc}"
            if message != self.last_save_error:
                self.append_log("ERROR: " + message)
                self.last_save_error = message
            return False

    def clear_console(self):
        self.output.configure(state="normal")
        self.output.delete("1.0", "end")
        self.output.configure(state="disabled")

    def append_log(self, line):
        self.output.configure(state="normal")
        self.output.insert("end", line + "\n")
        self.output.see("end")
        self.output.configure(state="disabled")

    def set_busy(self, busy, status):
        self.busy = busy
        state = "disabled" if busy else "normal"
        self.launch_button.configure(state=state)
        self.update_button.configure(state=state)
        self.open_folder_button.configure(state=state)
        self.benchmark_button.configure(state=state)
        self.refresh_lan_button.configure(state=state)
        self.copy_lan_button.configure(state=state)
        self.host_lan_button.configure(state=state)
        self.status.set(status)

    def run_background(self, status, action):
        if self.busy:
            return
        self.set_busy(True, status)

        def log(line):
            self.root.after(0, self.append_log, line)

        def worker():
            error = None
            try:
                action(log)
            except (LauncherError, OSError) as exc:
                error = str(exc)
            self.root.after(0, self.finish_task, error)

        threading.Thread(target=worker, daemon=True).start()

    def finish_task(self, error):
        self.set_busy(False, "Error" if error else "Listo")
        if error:
            self.append_log("ERROR: " + error)
            messagebox.showerror("T5Jool", error, parent=self.root)
        else:
            self.append_log("Proceso terminado.")

    def launch_game(self):
        self._launch_game(host_lan=False)

    def host_multiplayer_lan(self):
        self._launch_game(host_lan=True)

    def _launch_game(self, host_lan):
        self.save_current_settings()
        try:
            fov = int(self.fov.get())
            if not 80 <= fov <= 110:
                raise LauncherError("El FOV debe estar entre 80 y 110.")
            connect = "" if host_lan else validate_connect_target(self.connect.get())
            if self.memory_limit.get() not in MEMORY_LIMITS:
                raise LauncherError("El límite de memoria seleccionado no es válido.")
            if self.graphics_quality.get() not in GRAPHICS_QUALITIES:
                raise LauncherError("La calidad gráfica seleccionada no es válida.")
            parse_resolution(self.resolution.get())
            if self.splitguest_controller.get() not in SPLIT_CONTROLLER_OPTIONS:
                raise LauncherError("Selecciona un slot de mando válido para el Jugador 2.")
            if host_lan:
                if self.mp_map.get() not in MP_MAPS:
                    raise LauncherError("Selecciona un mapa multijugador válido.")
                if self.mp_mode.get() not in MP_GAME_TYPES:
                    raise LauncherError("Selecciona un modo multijugador válido.")
                self.lan_ip = detect_lan_ipv4()
                self._update_lan_connection_text()
                if not self.lan_ip:
                    raise LauncherError(
                        "No se pudo detectar una IPv4 LAN utilizable. Comprueba tu conexión "
                        "de red y pulsa «Detectar IP» para volver a intentarlo."
                    )
                executable = EXECUTABLES["Multijugador"]
            else:
                executable = EXECUTABLES[self.mode.get()]
            if not executable.is_file():
                raise LauncherError(
                    f"No se encontró {executable}. Usa «Actualizar y recompilar» primero."
                )
            if not shutil.which("systemd-run"):
                raise LauncherError("No se encontró systemd-run; no se puede aplicar el límite de memoria.")
            if self.mod.get() != NO_MOD and (
                not self.mod.get()
                or any(char not in "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-" for char in self.mod.get())
            ):
                raise LauncherError("El nombre del mod contiene caracteres no admitidos.")
        except (ValueError, LauncherError) as exc:
            messagebox.showerror("Opciones inválidas", str(exc), parent=self.root)
            return

        if self.save_callback is not None:
            self.root.after_cancel(self.save_callback)
            self.save_callback = None
        settings = {
            "executable": executable,
            "resolution": self.resolution.get(),
            "fullscreen": self.fullscreen.get(),
            "fps": self.fps.get(),
            "fov": fov,
            "connect": connect,
            "mod": self.mod.get(),
            "memory_limit": self.memory_limit.get(),
            "graphics_quality": self.graphics_quality.get(),
            "mp_map": self.mp_map.get(),
            "mp_mode": self.mp_mode.get(),
            "lan_ip": self.lan_ip or "",
            "mode": self.mode.get(),
            "split_screen": self.split_screen.get(),
            "splitguest_controller": self.splitguest_controller.get(),
        }

        def action(log):
            game_directory = ensure_game_directory(log)
            ensure_dxvk_config(game_directory, log)
            if settings["mod"] != NO_MOD:
                mod_file = game_directory / "mods" / settings["mod"] / "mod.ff"
                if not mod_file.is_file():
                    raise LauncherError(f"No se encontró el archivo del mod seleccionado: {mod_file}")
                self.root.after(0, self.refresh_mods, game_directory)
            self.root.after(0, self._refresh_game_directory_status)
            command = [
                shutil.which("systemd-run"),
                "--user",
                "--scope",
            ]
            memory_properties = MEMORY_LIMITS[settings["memory_limit"]]
            if memory_properties is not None:
                memory_max, memory_high = memory_properties
                command.extend(["-p", f"MemoryMax={memory_max}", "-p", f"MemoryHigh={memory_high}"])
            command.extend(
                [
                    "--",
                    *build_game_arguments(
                        settings,
                        settings["executable"],
                        game_directory,
                        host_lan=host_lan,
                    ),
                ]
            )
            env = os.environ.copy()
            env["BO1_GAME_DIR"] = str(game_directory)
            env["DXVK_CONFIG_FILE"] = str(game_directory / "dxvk.conf")
            run_command(command, ROOT, env, log)

        status = "Iniciando host LAN..." if host_lan else "Iniciando juego..."
        self.run_background(status, action)

    def calibrate_graphics(self):
        if self.busy:
            return
        if not messagebox.askyesno(
            "Calibración gráfica",
            "Se ejecutarán siete pruebas de Kino der Toten. Cada una tarda aproximadamente "
            "45 segundos y la ventana del juego se cerrará entre pruebas.\n\n"
            "La medición principal usa MangoHud sin mostrar el overlay. Si no está instalado, "
            "se usará XDamage, una estimación de actividad de repintado (no un contador exacto "
            "de presentaciones). Guarda tu partida y cierra cualquier otra instancia del juego "
            "antes de continuar.",
            parent=self.root,
        ):
            return
        self.save_current_settings()
        settings = self.current_settings()
        self.run_background(
            "Calibrando gráficos...",
            lambda log: self.run_graphics_benchmark(settings, log),
        )

    def run_graphics_benchmark(self, settings, log):
        game_directory = ensure_game_directory(log)
        ensure_dxvk_config(game_directory, log)
        if settings["memory_limit"] not in MEMORY_LIMITS:
            raise LauncherError("El límite de memoria seleccionado no es válido.")
        executable = EXECUTABLES["Zombies / Campaña"]
        if not executable.is_file():
            raise LauncherError(f"No se encontró {executable}; compila primero el modo Zombies/Campaña.")
        systemd_run = shutil.which("systemd-run")
        if not systemd_run:
            raise LauncherError("No se encontró systemd-run para ejecutar el benchmark de forma aislada.")

        monitor = X11DamageMonitor()
        try:
            existing_games = running_game_processes()
            if existing_games:
                details = ", ".join(f"{name} (PID {pid})" for name, pid in existing_games)
                raise LauncherError(f"Cierra la instancia del juego que ya está abierta: {details}.")

            mangohud = shutil.which("mangohud")
            method = "MangoHud, registro silencioso"
            if not mangohud:
                method = "XDamage, proxy aproximado de repintado"
                log("MangoHud no está instalado; se usará la medición aproximada de XDamage.")
            BENCHMARK_LOG.parent.mkdir(parents=True, exist_ok=True)
            self._write_benchmark_log(
                f"=== {datetime.now().astimezone().isoformat(timespec='seconds')} | "
                f"Inicio; método={method}; warm-up={BENCHMARK_STARTUP_SECONDS}s; "
                f"muestreo={BENCHMARK_SAMPLE_SECONDS}s ==="
            )
            log(f"Resultados detallados: {BENCHMARK_LOG}")

            results = []
            for index, (resolution, profile) in enumerate(BENCHMARK_TRIALS, start=1):
                log(f"Prueba {index}/{len(BENCHMARK_TRIALS)}: {resolution} · {profile}")
                try:
                    result = self._run_benchmark_trial(
                        index,
                        resolution,
                        profile,
                        settings,
                        game_directory,
                        executable,
                        systemd_run,
                        mangohud,
                        monitor,
                    )
                except BenchmarkCleanupError:
                    raise
                except (LauncherError, OSError, subprocess.SubprocessError) as exc:
                    result = {
                        "resolution": resolution,
                        "profile": profile,
                        "error": str(exc),
                    }
                    self._write_benchmark_log(
                        f"{datetime.now().astimezone().isoformat(timespec='seconds')} | "
                        f"{resolution} | {profile} | ERROR: {exc}"
                    )
                    log(f"Prueba fallida: {exc}")
                results.append(result)

            recommendation = recommend_benchmark_result(results)
            if recommendation:
                self._write_benchmark_log(
                    "RECOMENDACIÓN: "
                    f"{recommendation['resolution']} · {recommendation['profile']} · "
                    f"{recommendation['average_fps']:.1f} FPS promedio; límite aplicado=60 FPS"
                )
            else:
                self._write_benchmark_log(
                    "RECOMENDACIÓN: ninguna configuración alcanzó 45 FPS de promedio."
                )
            self.root.after(0, self.apply_benchmark_recommendation, recommendation)
        finally:
            monitor.close()

    def _run_benchmark_trial(
        self,
        index,
        resolution,
        profile,
        settings,
        game_directory,
        executable,
        systemd_run,
        mangohud,
        monitor,
    ):
        unit_name = f"t5jool-benchmark-{os.getpid()}-{time.time_ns()}-{index}.scope"
        command = [
            systemd_run,
            "--user",
            "--scope",
            f"--unit={unit_name}",
        ]
        memory_properties = MEMORY_LIMITS.get(settings["memory_limit"])
        if memory_properties is not None:
            memory_max, memory_high = memory_properties
            command.extend(["-p", f"MemoryMax={memory_max}", "-p", f"MemoryHigh={memory_high}"])

        game_command = [
            str(executable),
            "+set",
            "fs_basepath",
            str(game_directory),
            "+set",
            "r_mode",
            resolution,
            "+set",
            "r_fullscreen",
            "1",
            "+set",
            "com_maxfps",
            "120",
            "+set",
            "r_vsync",
            "0",
            "+set",
            "cg_fov_default",
            str(settings["fov"]),
            *BENCHMARK_PROFILES[profile],
            "+devmap",
            "zombie_theater",
        ]
        if mangohud:
            game_command = [mangohud, "--dlsym", *game_command]
        command.extend(["--", *game_command])

        env = os.environ.copy()
        env["BO1_GAME_DIR"] = str(game_directory)
        env["DXVK_CONFIG_FILE"] = str(game_directory / "dxvk.conf")

        with tempfile.TemporaryDirectory(prefix=f"t5jool-benchmark-{index}-") as temporary_directory:
            output_directory = Path(temporary_directory)
            output_path = output_directory / "engine-output.log"
            if mangohud:
                env["MANGOHUD"] = "1"
                env["MANGOHUD_CONFIG"] = (
                    "toggle_logging=Shift_L+F2,"
                    f"log_duration={BENCHMARK_SAMPLE_SECONDS},"
                    "log_interval=100,"
                    "fps,"
                    f"output_folder={output_directory}"
                )
            window = None
            process = None
            stdout_file = output_path.open("w", encoding="utf-8")
            try:
                process = subprocess.Popen(
                    command,
                    cwd=str(ROOT),
                    env=env,
                    stdout=stdout_file,
                    stderr=subprocess.STDOUT,
                    text=True,
                )
                started = time.monotonic()
                window_deadline = started + BENCHMARK_WINDOW_TIMEOUT_SECONDS
                while time.monotonic() < window_deadline:
                    return_code = process.poll()
                    if return_code is not None:
                        raise LauncherError(
                            f"El juego terminó antes de abrir una ventana (código {return_code}); "
                            "revisa la consola del lanzador."
                        )
                    window = monitor.find_game_window(unit_name)
                    if window is not None:
                        break
                    time.sleep(0.5)
                if window is None:
                    raise LauncherError(
                        "No se encontró una ventana del juego en el scope del benchmark."
                    )

                method = "XDamage (proxy aproximado)"
                metrics = None
                if mangohud:
                    self._log_from_worker(
                        "Cuando estés jugando, pulsa Shift izq + F2 y juega "
                        f"{BENCHMARK_SAMPLE_SECONDS} s."
                    )
                    deadline = time.monotonic() + 300
                    last_size, stable_since = None, 0.0
                    while time.monotonic() < deadline:
                        if process.poll() is not None:
                            raise LauncherError("El juego se cerró antes de terminar la medición.")
                        size = sum(f.stat().st_size for f in output_directory.glob("*.csv")
                                   if not f.name.endswith("_summary.csv"))
                        if size != last_size:
                            last_size, stable_since = size, time.monotonic()
                        elif size and time.monotonic() - stable_since >= 12:
                            metrics = self._read_mangohud_metrics(output_directory)
                            if metrics is not None:
                                break
                        time.sleep(0.5)
                    if metrics is None:
                        raise LauncherError("MangoHud no entregó datos en 5 minutos.")
                    method = "MangoHud (inicio manual)"
                else:
                    self._wait_for_benchmark_deadline(process, started + BENCHMARK_STARTUP_SECONDS)

                if metrics is None:
                    average_fps, minimum_fps, repaint_count = monitor.measure_damage_rate(
                        window, BENCHMARK_SAMPLE_SECONDS
                    )
                    metrics = (average_fps, minimum_fps, repaint_count)
                average_fps, minimum_fps, sample_count = metrics
                result = {
                    "resolution": resolution,
                    "profile": profile,
                    "average_fps": average_fps,
                    "minimum_fps": minimum_fps,
                    "sample_count": sample_count,
                    "method": method,
                }
                self._write_benchmark_log(
                    f"{datetime.now().astimezone().isoformat(timespec='seconds')} | "
                    f"{resolution} | {profile} | promedio={average_fps:.1f} FPS | "
                    f"mínimo={minimum_fps:.1f} FPS | muestras={sample_count} | método={method}"
                )
                self._log_from_worker(
                    f"Resultado: promedio {average_fps:.1f} FPS, mínimo {minimum_fps:.1f} FPS "
                    f"({method})."
                )
                return result
            finally:
                if process is not None:
                    self._stop_benchmark_process(process, unit_name, monitor, window)
                stdout_file.close()

    @staticmethod
    def _wait_for_benchmark_deadline(process, deadline):
        while time.monotonic() < deadline:
            return_code = process.poll()
            if return_code is not None:
                raise LauncherError(
                    f"El juego terminó durante la medición (código {return_code})."
                )
            time.sleep(min(0.25, max(0.01, deadline - time.monotonic())))

    @staticmethod
    def _read_mangohud_metrics(directory):
        values = []
        for csv_path in directory.glob("*.csv"):
            try:
                with csv_path.open("r", encoding="utf-8-sig", newline="") as csv_file:
                    lines = csv_file.read().splitlines()
                    start = next((i for i, line in enumerate(lines)
                                  if "fps" in line.strip().lower().split(",")), None)
                    if start is None:
                        continue
                    reader = csv.DictReader(lines[start:])
                    fps_column = next(
                        (key for key in (reader.fieldnames or ()) if key.strip().lower() == "fps"),
                        None,
                    )
                    if fps_column is None:
                        continue
                    for row in reader:
                        try:
                            fps = float(row[fps_column])
                        except (TypeError, ValueError):
                            continue
                        if math.isfinite(fps) and fps >= 0:
                            values.append(fps)
            except (OSError, csv.Error):
                continue
        if not values:
            return None
        return statistics.fmean(values), min(values), len(values)

    @staticmethod
    def _write_benchmark_log(line):
        with BENCHMARK_LOG.open("a", encoding="utf-8") as benchmark_file:
            benchmark_file.write(line + "\n")

    def _log_from_worker(self, line):
        self.root.after(0, self.append_log, line)

    def _stop_benchmark_process(self, process, unit_name, monitor, window):
        if process.poll() is not None:
            return
        if window is not None:
            monitor.request_close(window)
        try:
            process.wait(timeout=12)
            return
        except subprocess.TimeoutExpired:
            pass

        systemctl = shutil.which("systemctl")
        if systemctl:
            try:
                subprocess.run(
                    [systemctl, "--user", "stop", unit_name],
                    check=False,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    timeout=15,
                )
            except subprocess.TimeoutExpired:
                pass
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired as exc:
            raise BenchmarkCleanupError(
                f"No se pudo cerrar el proceso del benchmark ({unit_name}); "
                "se detuvo la secuencia para no solapar pruebas."
            ) from exc

    def apply_benchmark_recommendation(self, recommendation):
        if recommendation is None:
            messagebox.showwarning(
                "Calibración completada",
                "Ninguna prueba registró un promedio de al menos 45 FPS. "
                f"Los resultados están en {BENCHMARK_LOG}; no se cambiaron tus ajustes.",
                parent=self.root,
            )
            return
        self.resolution.set(recommendation["resolution"])
        self.graphics_quality.set(recommendation["profile"])
        self.fps.set("60")
        if not self.save_current_settings():
            messagebox.showwarning(
                "Configuración no guardada",
                "Se aplicaron los ajustes recomendados en el lanzador, pero no se pudieron "
                f"guardar en {CONFIG_PATH}. Revisa la consola y guarda de nuevo.",
                parent=self.root,
            )
            return
        self.append_log(
            f"Recomendación aplicada: {recommendation['resolution']} · "
            f"{recommendation['profile']} · {recommendation['average_fps']:.1f} FPS; límite 60."
        )
        messagebox.showinfo(
            "Calibración completada",
            f"Mejor configuración para este PC:\n\n"
            f"{recommendation['resolution']} · {recommendation['profile']}\n"
            f"Promedio: {recommendation['average_fps']:.1f} FPS "
            f"(mínimo: {recommendation['minimum_fps']:.1f} FPS)\n\n"
            f"Se aplicó y guardó con límite de 60 FPS.\nResultados: {BENCHMARK_LOG}",
            parent=self.root,
        )

    def open_game_folder(self):
        xdg_open = shutil.which("xdg-open")
        if not xdg_open:
            messagebox.showerror("No disponible", "No se encontró xdg-open.", parent=self.root)
            return

        def action(log):
            game_directory = ensure_game_directory(log)
            ensure_dxvk_config(game_directory, log)
            self.root.after(0, self.refresh_mods, game_directory)
            self.root.after(0, self._refresh_game_directory_status)
            run_command([xdg_open, str(game_directory)], game_directory, os.environ.copy(), log)

        self.run_background("Abriendo carpeta...", action)

    def update_and_build(self):
        def action(log):
            env = os.environ.copy()
            env["GIT_TERMINAL_PROMPT"] = "0"
            run_command(["git", "pull", "--rebase", "origin", "main"], ROOT, env, log)
            env["DXVK_NATIVE_PREFIX"] = env.get("DXVK_NATIVE_PREFIX", DXVK_DEFAULT)
            run_command(["bash", str(BUILD_SCRIPT)], ROOT, env, log)

        self.run_background("Actualizando y compilando...", action)

    def close(self):
        if self.busy:
            messagebox.showinfo(
                "Tarea en curso",
                "Espera a que termine el proceso antes de cerrar el lanzador.",
                parent=self.root,
            )
            return
        self.root.destroy()


def main():
    root = tk.Tk()
    T5JoolLauncher(root)
    root.mainloop()


if __name__ == "__main__":
    main()
