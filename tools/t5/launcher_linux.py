#!/usr/bin/env python3
"""Lightweight Linux launcher for T5Jool."""

import ipaddress
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import threading
import tkinter as tk
from tkinter import messagebox, ttk
from tkinter.scrolledtext import ScrolledText


ROOT = Path(__file__).resolve().parents[2]
GAME_DIRECTORY = Path.home() / "Games" / "BlackOps"
DXVK_DEFAULT = "/home/xnmasterxn/dxvk-native-master/usr"
BUILD_SCRIPT = ROOT / "tools/t5/build_linux.sh"
CONFIG_PATH = Path.home() / ".config" / "t5jool_launcher.json"
EXECUTABLES = {
    "Zombies / Campaña": ROOT / "build-linux-sp/T5Jool",
    "Multijugador": ROOT / "build-linux-mp/T5Jool-MP",
}
RESOLUTIONS = ("1920x1080", "1600x900", "1280x720")
FPS_LIMITS = ("60", "90", "120")
MEMORY_LIMITS = {
    "4.0G": ("4.0G", "3.5G"),
    "4.5G": ("4.5G", "4.0G"),
    "5.0G": ("5.0G", "4.5G"),
    "Sin límite": None,
}
GRAPHICS_QUALITIES = {
    "Fluido (Intel UHD)": (
        "+set", "r_aaSamples", "1",
        "+set", "r_picmip_manual", "1",
        "+set", "r_picmip", "2",
        "+set", "sm_enable", "0",
        "+set", "r_specular", "0",
        "+set", "r_distortion", "0",
    ),
    "Equilibrado": (
        "+set", "r_aaSamples", "1",
        "+set", "r_picmip_manual", "1",
        "+set", "r_picmip", "1",
        "+set", "sm_enable", "0",
    ),
    "Alto": (
        "+set", "r_aaSamples", "1",
        "+set", "r_picmip_manual", "1",
        "+set", "r_picmip", "0",
    ),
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
    "graphics_quality": "Fluido (Intel UHD)",
    "connect": "",
}

BACKGROUND = "#111318"
PANEL = "#191d25"
PANEL_EDGE = "#2a303b"
FOREGROUND = "#e8eaf0"
MUTED = "#a0a6b3"
ACCENT = "#e24b3b"


class LauncherError(Exception):
    pass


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

    for key in ("mode", "resolution", "fps", "memory_limit", "graphics_quality"):
        value = saved.get(key)
        choices = {
            "mode": EXECUTABLES,
            "resolution": RESOLUTIONS,
            "fps": FPS_LIMITS,
            "memory_limit": MEMORY_LIMITS,
            "graphics_quality": GRAPHICS_QUALITIES,
        }[key]
        if isinstance(value, str) and value in choices:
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
        ):
            variable.trace_add("write", self.schedule_save)
        if GAME_DIRECTORY.is_dir():
            self.refresh_mods(GAME_DIRECTORY)
        for warning in self.startup_warnings:
            self.append_log("AVISO: " + warning)
        if not GAME_DIRECTORY.is_dir():
            self.append_log(
                f"Carpeta del juego no encontrada: {GAME_DIRECTORY}. "
                "La partición NTFS ya no se monta automáticamente."
            )
        self.root.protocol("WM_DELETE_WINDOW", self.close)

    def _refresh_game_directory_status(self):
        state = "DISPONIBLE" if GAME_DIRECTORY.is_dir() else "NO ENCONTRADA"
        self.game_directory_status.set(f"{state}  ·  {GAME_DIRECTORY}")

    def configure_style(self):
        self.root.title("T5Jool - Linux")
        self.root.geometry("850x820")
        self.root.minsize(740, 700)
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
            state="readonly",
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
        self._bind_hover(self.launch_button, "Accent.TButton", "AccentHover.TButton")
        self._bind_hover(self.update_button, "T5.TButton", "T5Hover.TButton")
        self._bind_hover(self.open_folder_button, "T5.TButton", "T5Hover.TButton")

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
        self.save_callback = self.root.after(450, self.save_current_settings)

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
        }

    def save_current_settings(self):
        self.save_callback = None
        try:
            self.settings = self.current_settings()
            save_settings(self.settings)
            self.last_save_error = None
        except OSError as exc:
            message = f"No se pudo guardar {CONFIG_PATH}: {exc}"
            if message != self.last_save_error:
                self.append_log("ERROR: " + message)
                self.last_save_error = message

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
        self.save_current_settings()
        try:
            fov = int(self.fov.get())
            if not 80 <= fov <= 110:
                raise LauncherError("El FOV debe estar entre 80 y 110.")
            connect = validate_connect_target(self.connect.get())
            if self.memory_limit.get() not in MEMORY_LIMITS:
                raise LauncherError("El límite de memoria seleccionado no es válido.")
            executable = EXECUTABLES[self.mode.get()]
            if not executable.is_file():
                raise LauncherError(
                    f"No se encontró {executable}. Usa «Actualizar y recompilar» primero."
                )
            if not shutil.which("systemd-run"):
                raise LauncherError("No se encontró systemd-run; no se puede aplicar el límite de memoria.")
            if self.graphics_quality.get() not in GRAPHICS_QUALITIES:
                raise LauncherError("La calidad gráfica seleccionada no es válida.")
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
                    str(settings["executable"]),
                    "+set",
                    "fs_basepath",
                    str(game_directory),
                    "+set",
                    "r_mode",
                    settings["resolution"],
                    "+set",
                    "r_fullscreen",
                    "1" if settings["fullscreen"] else "0",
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
                command.extend(["+set", "fs_game", "mods/" + settings["mod"]])
            if settings["connect"]:
                command.extend(["+connect", settings["connect"]])
            env = os.environ.copy()
            env["BO1_GAME_DIR"] = str(game_directory)
            env["DXVK_CONFIG_FILE"] = str(game_directory / "dxvk.conf")
            run_command(command, ROOT, env, log)

        self.run_background("Iniciando juego...", action)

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
