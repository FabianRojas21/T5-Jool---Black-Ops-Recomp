#!/usr/bin/env python3
"""Lightweight Linux launcher for T5Jool."""

import ipaddress
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import threading
import tkinter as tk
from tkinter import messagebox, ttk
from tkinter.scrolledtext import ScrolledText


ROOT = Path(__file__).resolve().parents[2]
DEVICE = Path("/dev/disk/by-uuid/B8363BE3363BA0F4")
MOUNT_POINT = Path("/media/xnmasterxn/B8363BE3363BA0F4")
GAME_SUBDIRECTORY = Path("Program Files (x86)") / "Call of Duty Black Ops"
EXPECTED_GAME_DIRECTORY = MOUNT_POINT / GAME_SUBDIRECTORY
DXVK_DEFAULT = "/home/xnmasterxn/dxvk-native-master/usr"
BUILD_SCRIPT = ROOT / "tools/t5/build_linux.sh"
EXECUTABLES = {
    "Zombies / Campaña": ROOT / "build-linux-sp/T5Jool",
    "Multijugador": ROOT / "build-linux-mp/T5Jool-MP",
}
RESOLUTIONS = ("1920x1080", "1600x900", "1280x720")
FPS_LIMITS = ("60", "90", "120")

BACKGROUND = "#111318"
PANEL = "#1a1e26"
FOREGROUND = "#e8eaf0"
MUTED = "#a0a6b3"
ACCENT = "#e24b3b"


class LauncherError(Exception):
    pass


def mounted_device_target():
    findmnt = shutil.which("findmnt")
    if not findmnt:
        return None
    result = subprocess.run(
        [findmnt, "--noheadings", "--output", "TARGET", "--source", str(DEVICE)],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode == 0 and result.stdout.strip():
        return Path(result.stdout.strip())
    if result.returncode == 1:
        return None
    raise LauncherError(result.stderr.strip() or "No se pudo consultar el punto de montaje.")


def ensure_game_directory(log):
    if not DEVICE.exists():
        raise LauncherError(f"No se encontró la partición del juego: {DEVICE}")

    mount_target = mounted_device_target()
    if mount_target is None:
        udisksctl = shutil.which("udisksctl")
        if not udisksctl:
            raise LauncherError("No se encontró udisksctl; no se puede montar la partición.")
        command = [udisksctl, "mount", "-b", str(DEVICE)]
        log("$ " + shlex.join(command))
        result = subprocess.run(command, capture_output=True, text=True, check=False)
        if result.stdout.strip():
            log(result.stdout.strip())
        if result.stderr.strip():
            log(result.stderr.strip())
        mount_target = mounted_device_target()
        if result.returncode != 0 and mount_target is None:
            raise LauncherError("Falló el montaje de la partición NTFS.")

    game_directory = (
        mount_target / GAME_SUBDIRECTORY if mount_target else EXPECTED_GAME_DIRECTORY
    )
    if not game_directory.is_dir():
        raise LauncherError(f"No se encontró la carpeta del juego: {game_directory}")
    return game_directory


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
        self.mode = tk.StringVar(value="Zombies / Campaña")
        self.resolution = tk.StringVar(value="1920x1080")
        self.fullscreen = tk.BooleanVar(value=True)
        self.fps = tk.StringVar(value="60")
        self.fov = tk.StringVar(value="95")
        self.connect = tk.StringVar()
        self.status = tk.StringVar(value="Listo")

        self.configure_style()
        self.build_ui()
        self.root.protocol("WM_DELETE_WINDOW", self.close)

    def configure_style(self):
        self.root.title("T5Jool - Linux")
        self.root.geometry("740x650")
        self.root.minsize(650, 580)
        self.root.configure(bg=BACKGROUND)

        style = ttk.Style(self.root)
        style.theme_use("clam")
        style.configure(".", background=BACKGROUND, foreground=FOREGROUND)
        style.configure("TFrame", background=BACKGROUND)
        style.configure("Panel.TFrame", background=PANEL)
        style.configure("TLabel", background=BACKGROUND, foreground=FOREGROUND)
        style.configure("Muted.TLabel", background=BACKGROUND, foreground=MUTED)
        style.configure("TLabelframe", background=PANEL, foreground=FOREGROUND)
        style.configure("TLabelframe.Label", background=PANEL, foreground=FOREGROUND)
        style.configure("TRadiobutton", background=PANEL, foreground=FOREGROUND)
        style.map("TRadiobutton", background=[("active", PANEL)])
        style.configure("TCheckbutton", background=PANEL, foreground=FOREGROUND)
        style.map("TCheckbutton", background=[("active", PANEL)])
        style.configure("TCombobox", fieldbackground="#252a34", foreground=FOREGROUND)
        style.map("TCombobox", fieldbackground=[("readonly", "#252a34")])
        style.configure(
            "Accent.TButton",
            background=ACCENT,
            foreground="#ffffff",
            padding=(16, 9),
            borderwidth=0,
        )
        style.map("Accent.TButton", background=[("active", "#c83e31")])
        style.configure("TButton", padding=(12, 8))

    def build_ui(self):
        outer = ttk.Frame(self.root, padding=22)
        outer.pack(fill="both", expand=True)
        ttk.Label(outer, text="T5Jool", font=("TkDefaultFont", 22, "bold")).pack(anchor="w")
        ttk.Label(
            outer,
            text="Lanzador nativo para Linux · Campaign, Zombies y Multijugador",
            style="Muted.TLabel",
        ).pack(anchor="w", pady=(2, 16))

        mode_panel = ttk.LabelFrame(outer, text="Modo de juego", padding=(14, 8))
        mode_panel.pack(fill="x", pady=(0, 10))
        for column, value in enumerate(EXECUTABLES):
            ttk.Radiobutton(
                mode_panel, text=value, value=value, variable=self.mode
            ).grid(row=0, column=column, sticky="w", padx=(0, 26), pady=4)

        options = ttk.LabelFrame(outer, text="Opciones", padding=14)
        options.pack(fill="x", pady=(0, 10))
        ttk.Label(options, text="Resolución").grid(row=0, column=0, sticky="w", pady=6)
        ttk.Combobox(
            options,
            textvariable=self.resolution,
            values=RESOLUTIONS,
            state="readonly",
            width=16,
        ).grid(row=0, column=1, sticky="w", padx=(12, 28), pady=6)

        ttk.Label(options, text="Límite de FPS").grid(row=0, column=2, sticky="w", pady=6)
        ttk.Combobox(
            options,
            textvariable=self.fps,
            values=FPS_LIMITS,
            state="readonly",
            width=8,
        ).grid(row=0, column=3, sticky="w", padx=(12, 0), pady=6)

        ttk.Label(options, text="FOV").grid(row=1, column=0, sticky="w", pady=6)
        tk.Spinbox(
            options,
            from_=80,
            to=110,
            textvariable=self.fov,
            width=8,
            bg="#252a34",
            fg=FOREGROUND,
            insertbackground=FOREGROUND,
            buttonbackground=PANEL,
            relief="flat",
        ).grid(row=1, column=1, sticky="w", padx=(12, 28), pady=6)
        ttk.Checkbutton(
            options, text="Pantalla completa", variable=self.fullscreen
        ).grid(row=1, column=2, columnspan=2, sticky="w", pady=6)

        ttk.Label(options, text="Conexión directa LAN (IPv4 o IPv4:puerto)").grid(
            row=2, column=0, columnspan=4, sticky="w", pady=(10, 4)
        )
        ttk.Entry(options, textvariable=self.connect).grid(
            row=3, column=0, columnspan=4, sticky="ew"
        )
        options.columnconfigure(3, weight=1)

        actions = ttk.Frame(outer)
        actions.pack(fill="x", pady=(2, 12))
        self.launch_button = ttk.Button(
            actions,
            text="Iniciar juego",
            style="Accent.TButton",
            command=self.launch_game,
        )
        self.launch_button.pack(side="left")
        self.update_button = ttk.Button(
            actions,
            text="Actualizar y recompilar",
            command=self.update_and_build,
        )
        self.update_button.pack(side="left", padx=(10, 0))
        ttk.Label(actions, textvariable=self.status, style="Muted.TLabel").pack(
            side="right"
        )

        log_panel = ttk.LabelFrame(outer, text="Consola", padding=8)
        log_panel.pack(fill="both", expand=True)
        self.output = ScrolledText(
            log_panel,
            height=12,
            bg="#0b0d11",
            fg=FOREGROUND,
            insertbackground=FOREGROUND,
            relief="flat",
            font=("TkFixedFont", 9),
            wrap="word",
            state="disabled",
        )
        self.output.pack(fill="both", expand=True)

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
        try:
            fov = int(self.fov.get())
            if not 80 <= fov <= 110:
                raise LauncherError("El FOV debe estar entre 80 y 110.")
            connect = validate_connect_target(self.connect.get())
            executable = EXECUTABLES[self.mode.get()]
            if not executable.is_file():
                raise LauncherError(
                    f"No se encontró {executable}. Usa «Actualizar y recompilar» primero."
                )
            if not shutil.which("systemd-run"):
                raise LauncherError("No se encontró systemd-run; no se puede aplicar el límite de memoria.")
        except (ValueError, LauncherError) as exc:
            messagebox.showerror("Opciones inválidas", str(exc), parent=self.root)
            return

        settings = {
            "executable": executable,
            "resolution": self.resolution.get(),
            "fullscreen": self.fullscreen.get(),
            "fps": self.fps.get(),
            "fov": fov,
            "connect": connect,
        }

        def action(log):
            game_directory = ensure_game_directory(log)
            command = [
                shutil.which("systemd-run"),
                "--user",
                "--scope",
                "-p",
                "MemoryMax=4.5G",
                "-p",
                "MemoryHigh=4G",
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
            ]
            if settings["connect"]:
                command.extend(["+connect", settings["connect"]])
            env = os.environ.copy()
            env["BO1_GAME_DIR"] = str(game_directory)
            run_command(command, ROOT, env, log)

        self.run_background("Iniciando juego...", action)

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
