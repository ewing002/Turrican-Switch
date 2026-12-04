#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Turrican Collection launcher (Windows, Tkinter) for the recompiled Switch games: Turrican Flashback,
Turrican Anthology Vol. I and Vol. II (one engine, one runtime; each game its own recompiled library,
bin\\turgame_<build id>.dll).

A row at the top picks the game; then every setting of the port in one window, and INDÍTÁS:
- Játék: the chosen game's folder (the player's own exefs\\ and romfs\\), checked against the builds the
  port was made from (the main module's build id);
- Kép: window or full screen, the window size and the full screen resolution, renderer (automatic / Vulkan / OpenGL), the 60 Hz switch in full
  screen, the software GPU for old PCs, the frame rate counter, the volume;
- Irányítás: the keyboard keys of the Switch buttons;
- Napló: the game's output (also user\\<game>\\last_run.log).

Packaged (PyInstaller, tools/package.sh) everything sits next to "Turrican Collection.exe": bin\\
(turrican.exe, the games' libraries and the DLLs), user\\<game>\\ (each game's larecomp.ini, saves, logs),
game\\Flashback, game\\Anthology_I, game\\Anthology_II (the default game folders). The display and key
settings are the same for all three: written into the started game's larecomp.ini. Launcher options:
launcher.json next to the launcher.
"""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

APP_NAME = 'Turrican Collection'
FROZEN = getattr(sys, 'frozen', False)
# Packaged: the launcher's folder; a source checkout: the repository (build\, work\launcher\)
PORT_DIR = Path(sys.executable).resolve().parent if FROZEN else Path(__file__).resolve().parent.parent
BIN_DIR = PORT_DIR / 'bin' if FROZEN else PORT_DIR / 'build'
GAME_EXE = BIN_DIR / 'turrican.exe'
USER_ROOT = PORT_DIR / 'user' if FROZEN else PORT_DIR / 'work' / 'launcher' / 'user'
GAME_ROOT = PORT_DIR / 'game' if FROZEN else PORT_DIR / 'dist' / 'Turrican Collection' / 'game'
CONFIG_FILE = (PORT_DIR if FROZEN else PORT_DIR / 'work' / 'launcher') / 'launcher.json'
PORT_ICON = (PORT_DIR / 'bin' / 'icon.png') if FROZEN else PORT_DIR / 'launcher' / 'turrican_port.png'
MSYS_BIN = Path(os.environ.get('MSYS2_ROOT', r'C:\msys64')) / 'clang64' / 'bin'
NO_WINDOW = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
MAX_LOG_LINES = 5000

# (key, name, default folder under game\\, the builds of its main the port was made from)
GAMES = [
    ('flashback', 'Turrican Flashback', 'Flashback', ('42197C234FA9AF6D', '995E954E8606F40F')),
    ('anthology_1', 'Turrican Anthology Vol. I', 'Anthology_I', ('10B0517E984211B0',)),
    ('anthology_2', 'Turrican Anthology Vol. II', 'Anthology_II', ('1639C5E84854A6DF',)),
]
GAME_NAMES = {key: name for key, name, _, _ in GAMES}
GAME_BUILDS = {key: builds for key, _, _, builds in GAMES}
BUILD_GAME = {build: key for key, _, _, builds in GAMES for build in builds}


def default_folder(key):
    return GAME_ROOT / next(folder for k, _, folder, _ in GAMES if k == key)


def user_dir(key):
    """The game's own data folder: larecomp.ini, saves, cache, logs."""
    return USER_ROOT / key


def ini_path(key):
    return user_dir(key) / 'larecomp.ini'


def migrate():
    """The single-game package kept Turrican Flashback's data straight in user\\: it moves to user\\flashback\\."""
    old, new = USER_ROOT, user_dir('flashback')
    if (old / 'larecomp.ini').exists() and not new.exists():
        new.mkdir(parents=True)
        for item in list(old.iterdir()):
            if item.name not in GAME_NAMES:
                try:
                    item.rename(new / item.name)
                except OSError:
                    pass


def game_library(build):
    """The recompiled library for a build: bin\\turgame_<build>.dll, or the single-game turgame.dll made from it."""
    own = BIN_DIR / f'turgame_{build}.dll'
    if own.exists():
        return own
    try:
        if (BIN_DIR / 'turgame.dll.id').read_text(encoding='ascii').strip().rpartition('-')[2].upper() == build:
            return BIN_DIR / 'turgame.dll'
    except OSError:
        pass
    return None


BG, PANEL, FIELD, TEXT, MUTED = '#16181d', '#1f2229', '#2a2e37', '#e8e8ea', '#9aa0aa'
ACCENT, ACCENT_HOT, RED, GREEN = '#f07a1a', '#ffa040', '#e05252', '#5cc46a'

DISPLAY_MODES = [('0', 'Ablakos'), ('1', 'Teljes képernyő')]
RENDERERS = [('auto', 'Automatikus (Vulkan, ha a videokártya tudja)'), ('vulkan', 'Vulkan'),
             ('opengl', 'OpenGL (régebbi videokártyákhoz)')]
SOFTWARE_GPU = [('auto', 'Automatikus (csak ha nincs Vulkan 1.3-as videokártya)'), ('on', 'Mindig (lassú, de bárhol fut)'),
                ('off', 'Soha')]
PROMPTS = [('auto', 'Automatikus (a csatlakoztatott kontroller szerint)'), ('nintendo', 'Nintendo Switch'),
           ('xbox', 'Xbox'), ('playstation', 'PlayStation')]
FPS_CORNERS = [('off', 'Ki'), ('top_left', 'Bal felső sarok'), ('top_right', 'Jobb felső sarok'),
               ('bottom_left', 'Bal alsó sarok'), ('bottom_right', 'Jobb alsó sarok')]
# Switch button (larecomp.ini bind_key_<slot>) -> (label, default key, SDL's name for it)
KEY_BUTTONS = [
    ('b', 'B (ugrás / vissza)', 'J'), ('a', 'A (OK)', 'K'),
    ('y', 'Y', 'I'), ('x', 'X', 'L'),
    ('l', 'L', 'Q'), ('r', 'R', 'E'),
    ('zl', 'ZL', '1'), ('zr', 'ZR', '3'),
    ('plus', '+ (szünet / menü)', 'Return'), ('minus', '−', 'Backspace'),
    ('ls_up', 'Bal kar fel', 'W'), ('ls_down', 'Bal kar le', 'S'),
    ('ls_left', 'Bal kar balra', 'A'), ('ls_right', 'Bal kar jobbra', 'D'),
    ('up', 'Iránykereszt fel', 'Up'), ('down', 'Iránykereszt le', 'Down'),
    ('left', 'Iránykereszt balra', 'Left'), ('right', 'Iránykereszt jobbra', 'Right'),
]
KEY_DEFAULTS = {slot: default for slot, _, default in KEY_BUTTONS}
TK_TO_SDL = {
    'space': 'Space', 'Shift_L': 'Left Shift', 'Shift_R': 'Right Shift', 'Control_L': 'Left Ctrl',
    'Control_R': 'Right Ctrl', 'Alt_L': 'Left Alt', 'Alt_R': 'Right Alt', 'Return': 'Return',
    'Escape': 'Escape', 'Tab': 'Tab', 'BackSpace': 'Backspace', 'Up': 'Up', 'Down': 'Down',
    'Left': 'Left', 'Right': 'Right', 'Insert': 'Insert', 'Delete': 'Delete', 'Home': 'Home',
    'End': 'End', 'Prior': 'PageUp', 'Next': 'PageDown', 'comma': ',', 'period': '.',
    'minus': '-', 'equal': '=', 'semicolon': ';', 'slash': '/', 'backslash': '\\',
    'bracketleft': '[', 'bracketright': ']', 'apostrophe': "'", 'grave': '`',
    'KP_Enter': 'Keypad Enter', 'KP_Add': 'Keypad +', 'KP_Subtract': 'Keypad -',
    'KP_Multiply': 'Keypad *', 'KP_Divide': 'Keypad /', 'KP_Decimal': 'Keypad .',
}
# Keys the game keeps for itself (F1 menu, F9, F11 full screen, F12 marker): never a button
RESERVED_KEYS = {'F1', 'F9', 'F11', 'F12'}

# Window sizes offered (16:9; those that fit the screen), and the larecomp.ini values behind the choices:
# window: remember_window = 1 (the size it was closed at) or remember_window = 0 + window_size = WxH;
# full screen: fullscreen_resolution = desktop or WxH (a display mode the monitor has).
WINDOW_SIZES = [(1280, 720), (1600, 900), (1920, 1080), (2560, 1440), (3200, 1800), (3840, 2160)]
WINDOW_REMEMBER = 'Ahogy legutóbb bezártam'
FS_DESKTOP = 'Asztali felbontás (ajánlott)'


class _DevMode(ctypes.Structure):
    _fields_ = [('dmDeviceName', ctypes.c_wchar * 32), ('dmSpecVersion', ctypes.c_ushort),
                ('dmDriverVersion', ctypes.c_ushort), ('dmSize', ctypes.c_ushort), ('dmDriverExtra', ctypes.c_ushort),
                ('dmFields', ctypes.c_ulong), ('dmPositionX', ctypes.c_long), ('dmPositionY', ctypes.c_long),
                ('dmDisplayOrientation', ctypes.c_ulong), ('dmDisplayFixedOutput', ctypes.c_ulong),
                ('dmColor', ctypes.c_short), ('dmDuplex', ctypes.c_short), ('dmYResolution', ctypes.c_short),
                ('dmTTOption', ctypes.c_short), ('dmCollate', ctypes.c_short), ('dmFormName', ctypes.c_wchar * 32),
                ('dmLogPixels', ctypes.c_ushort), ('dmBitsPerPel', ctypes.c_ulong), ('dmPelsWidth', ctypes.c_ulong),
                ('dmPelsHeight', ctypes.c_ulong), ('dmDisplayFlags', ctypes.c_ulong),
                ('dmDisplayFrequency', ctypes.c_ulong), ('dmICMMethod', ctypes.c_ulong),
                ('dmICMIntent', ctypes.c_ulong), ('dmMediaType', ctypes.c_ulong), ('dmDitherType', ctypes.c_ulong),
                ('dmReserved1', ctypes.c_ulong), ('dmReserved2', ctypes.c_ulong),
                ('dmPanningWidth', ctypes.c_ulong), ('dmPanningHeight', ctypes.c_ulong)]


def display_modes():
    """((desktop w, h), the main display's resolutions largest first, at least 1024x576), from Windows."""
    sizes, desktop = set(), None
    try:
        user32 = ctypes.windll.user32
        mode = _DevMode()
        mode.dmSize = ctypes.sizeof(_DevMode)
        if user32.EnumDisplaySettingsW(None, -1, ctypes.byref(mode)):  # ENUM_CURRENT_SETTINGS
            desktop = (mode.dmPelsWidth, mode.dmPelsHeight)
        i = 0
        while user32.EnumDisplaySettingsW(None, i, ctypes.byref(mode)):
            if mode.dmPelsWidth >= 1024 and mode.dmPelsHeight >= 576:
                sizes.add((mode.dmPelsWidth, mode.dmPelsHeight))
            i += 1
    except (AttributeError, OSError):
        pass
    if desktop:
        sizes.add(desktop)
    return desktop, sorted(sizes, key=lambda s: (s[0] * s[1], s[0]), reverse=True)


def size_label(w, h):
    return f'{w} × {h}'


def parse_size(text):
    """'1920 × 1080' / '1920x1080' -> (1920, 1080), else None."""
    parts = text.replace('×', 'x').replace(' ', '').lower().split('x')
    if len(parts) == 2 and all(p.isdigit() for p in parts):
        return int(parts[0]), int(parts[1])
    return None


# ---- the game files ------------------------------------------------------------------------------
def nso_build_id(path):
    """The first 8 bytes of an NSO's module id, as the .id file writes it; None when not an NSO."""
    try:
        with open(path, 'rb') as f:
            head = f.read(0x60)
    except OSError:
        return None
    if len(head) < 0x60 or head[:4] != b'NSO0':
        return None
    return head[0x40:0x48].hex().upper()


def game_root(folder):
    """The folder that holds exefs\\ and romfs\\: the chosen one, or its parent when exefs\\ or romfs\\
    itself was chosen."""
    folder = Path(folder)
    if folder.name.lower() in ('exefs', 'romfs') and (folder.parent / 'exefs').is_dir():
        return folder.parent
    return folder


# ---- settings ------------------------------------------------------------------------------------
def read_ini(path):
    values = {}
    try:
        for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
            if '=' in line and not line.lstrip().startswith('#'):
                key, _, value = line.partition('=')
                values[key.strip()] = value.strip()
    except OSError:
        pass
    return values


def write_ini(path, updates):
    """Changes only the given keys of a larecomp.ini; the game's own lines stay."""
    try:
        lines = path.read_text(encoding='utf-8', errors='replace').splitlines()
    except OSError:
        lines = []
    left = {k: str(v) for k, v in updates.items()}
    for i, line in enumerate(lines):
        key = line.partition('=')[0].strip()
        if '=' in line and key in left:
            lines[i] = f'{key} = {left.pop(key)}'
    lines += [f'{key} = {value}' for key, value in left.items()]
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8')


def load_config():
    try:
        config = json.loads(CONFIG_FILE.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        config = {}
    games = config.setdefault('games', {})
    if config.get('game') and 'flashback' not in games:  # (the single-game launcher's one folder)
        games['flashback'] = config['game']
    config.pop('game', None)
    for key in GAME_NAMES:  # the default folder when none is chosen, or the chosen one is gone and it has the game
        default = default_folder(key)
        if not games.get(key) or (not (Path(games[key]) / 'exefs' / 'main').is_file() and
                                  (default / 'exefs' / 'main').is_file()):
            games[key] = str(default)
    if config.get('selected') not in GAME_NAMES:
        config['selected'] = GAMES[0][0]
    return config


def save_config(config):
    CONFIG_FILE.parent.mkdir(parents=True, exist_ok=True)
    CONFIG_FILE.write_text(json.dumps(config, indent=1, ensure_ascii=False), encoding='utf-8')


class Launcher(tk.Tk):
    def __init__(self):
        super().__init__()
        migrate()
        self.config_data = load_config()
        self.title(APP_NAME)
        self.configure(bg=BG)
        self.withdraw()  # shown once sized and centered (place_window)
        self.protocol('WM_DELETE_WINDOW', self.on_close)
        self.process = None
        self.log_queue = queue.Queue()
        self.photos = {}
        self.capturing = None
        self.style_setup()
        if PORT_ICON.exists():
            icon = self.photo('window', PORT_ICON, 64)
            if icon:
                self.iconphoto(True, icon)

        if '--game' in sys.argv[:-1] and sys.argv[sys.argv.index('--game') + 1] in GAME_NAMES:
            self.config_data['selected'] = sys.argv[sys.argv.index('--game') + 1]
        self.selected = tk.StringVar(value=self.config_data['selected'])
        ini = read_ini(ini_path(self.selected.get()))
        self.game_var = tk.StringVar(value=self.config_data['games'].get(self.selected.get(), ''))
        self.display_var = tk.StringVar(value=dict(DISPLAY_MODES).get(ini.get('fullscreen', '0'), DISPLAY_MODES[0][1]))
        self.renderer_var = tk.StringVar(value=dict(RENDERERS).get(ini.get('renderer', 'auto'), RENDERERS[0][1]))
        self.window_size_var = tk.StringVar(value=self.window_choice(ini))
        self.fs_res_var = tk.StringVar(value=self.fs_choice(ini))
        self.software_var = tk.StringVar(value=dict(SOFTWARE_GPU).get(self.config_data.get('software_gpu', 'auto'),
                                                                      SOFTWARE_GPU[0][1]))
        self.refresh_var = tk.BooleanVar(value=self.config_data.get('refresh_switch', True))
        self.fps_var = tk.StringVar(value=dict(FPS_CORNERS).get(ini.get('show_fps', 'off'), FPS_CORNERS[0][1]))
        try:
            volume = round(float(ini.get('volume', '1')) * 100)
        except ValueError:
            volume = 100
        self.volume_var = tk.IntVar(value=max(0, min(100, volume)))
        self.prompts_var = tk.StringVar(value=dict(PROMPTS).get(ini.get('prompts', 'auto'), PROMPTS[0][1]))
        self.hide_var = tk.BooleanVar(value=self.config_data.get('hide_while_playing', True))
        self.keys = {slot: tk.StringVar(value=ini.get(f'bind_key_{slot}', '')) for slot, _, _ in KEY_BUTTONS}
        for slot, var in self.keys.items():  # the defaults show as such
            if var.get() == KEY_DEFAULTS[slot]:
                var.set('')
        self.status_var = tk.StringVar(value='')

        self.build_header()
        self.build_game_picker()
        self.notebook = ttk.Notebook(self)
        self.notebook.pack(fill='both', expand=True, padx=16, pady=(0, 8))
        self.build_game_tab()
        self.build_display_tab()
        self.build_controls_tab()
        self.build_log_tab()
        self.build_footer()
        self.game_var.trace_add('write', lambda *_: self.refresh_game())
        self.refresh_picker()
        self.refresh_game()
        self.place_window()
        self.after(100, self.pump_log)
        if '--play' in sys.argv:  # start at once with the saved settings (the desktop shortcut's option)
            self.after(300, self.play)
        if '--shot' in sys.argv[:-1]:  # (test: each tab's picture into <prefix>-<n>.png, then quit)
            self.after(800, self.test_shots, sys.argv[sys.argv.index('--shot') + 1], 0)

    def test_shots(self, prefix, n):
        tabs = self.notebook.tabs()
        if n >= len(tabs):
            self.destroy()
            return
        self.notebook.select(tabs[n])
        self.lift()
        self.attributes('-topmost', True)

        def grab():
            from PIL import ImageGrab
            self.update()
            x, y = self.winfo_rootx(), self.winfo_rooty()
            ImageGrab.grab((x, y, x + self.winfo_width(), y + self.winfo_height()), all_screens=True).save(f'{prefix}-{n}.png')
            self.test_shots(prefix, n + 1)
        self.after(400, grab)

    # ---- look ---------------------------------------------------------------------------------
    def style_setup(self):
        style = ttk.Style(self)
        style.theme_use('clam')
        style.configure('.', background=BG, foreground=TEXT, fieldbackground=FIELD, font=('Segoe UI', 10),
                        bordercolor=PANEL, lightcolor=PANEL, darkcolor=PANEL)
        style.configure('TNotebook', background=BG, borderwidth=0)
        style.configure('TNotebook.Tab', background=PANEL, foreground=MUTED, padding=(16, 7), font=('Segoe UI', 10, 'bold'))
        style.map('TNotebook.Tab', background=[('selected', FIELD)], foreground=[('selected', ACCENT)])
        style.configure('TFrame', background=PANEL)
        style.configure('Panel.TLabel', background=PANEL, foreground=TEXT)
        style.configure('Muted.TLabel', background=PANEL, foreground=MUTED, font=('Segoe UI', 9))
        style.configure('Section.TLabel', background=PANEL, foreground=ACCENT, font=('Segoe UI', 11, 'bold'))
        style.configure('TCheckbutton', background=PANEL, foreground=TEXT, indicatorbackground=FIELD,
                        indicatorforeground=ACCENT, indicatormargin=(0, 0, 8, 0))
        style.map('TCheckbutton', background=[('active', PANEL)],
                  indicatorbackground=[('selected', FIELD), ('active', '#383d48')])
        style.configure('TButton', background=FIELD, foreground=TEXT, padding=(10, 5), borderwidth=0)
        style.map('TButton', background=[('active', '#383d48')])
        style.configure('Play.TButton', background=ACCENT, foreground='#1a1a1a', font=('Segoe UI', 14, 'bold'), padding=(28, 10))
        style.map('Play.TButton', background=[('disabled', '#5a4a3a'), ('active', ACCENT_HOT)])
        style.configure('Stop.TButton', background=RED, foreground='#ffffff', font=('Segoe UI', 11, 'bold'), padding=(16, 10))
        style.map('Stop.TButton', background=[('active', '#f06a6a')])
        style.configure('TCombobox', fieldbackground=FIELD, background=FIELD, foreground=TEXT, arrowcolor=TEXT)
        style.map('TCombobox', fieldbackground=[('readonly', FIELD)], foreground=[('readonly', TEXT)])
        style.configure('Horizontal.TScale', background=PANEL, troughcolor=FIELD)
        self.option_add('*TCombobox*Listbox.background', FIELD)
        self.option_add('*TCombobox*Listbox.foreground', TEXT)
        self.option_add('*TCombobox*Listbox.selectBackground', ACCENT)

    def place_window(self):
        """At least as big as everything in it, the saved size when that is bigger, centered."""
        self.update_idletasks()
        need_w = self.winfo_reqwidth()
        need_h = self.winfo_reqheight() - self.notebook.winfo_reqheight()
        need_h += max(tab.winfo_reqheight() for tab in self.notebook.winfo_children()) + 40
        screen_w, screen_h = self.winfo_screenwidth(), self.winfo_screenheight()
        width, height = max(need_w, 760), need_h
        saved = str(self.config_data.get('geometry', ''))
        if 'x' in saved:
            try:
                saved_w, saved_h = (int(v) for v in saved.split('x'))
                width, height = max(width, saved_w), max(height, saved_h)
            except ValueError:
                pass
        width, height = min(width, screen_w - 40), min(height, screen_h - 80)
        self.minsize(min(need_w, width), min(need_h, height))
        self.geometry(f'{width}x{height}+{max(0, (screen_w - width) // 2)}+{max(0, (screen_h - height) // 2 - 20)}')
        self.deiconify()

    def photo(self, key, path, size):
        """A PhotoImage of an image file at size x size, None without Pillow or the file."""
        try:
            from PIL import Image, ImageTk
            image = Image.open(path).convert('RGBA').resize((size, size), Image.LANCZOS)
        except Exception:  # noqa: BLE001
            return None
        self.photos[key] = ImageTk.PhotoImage(image)
        return self.photos[key]

    def build_header(self):
        header = tk.Frame(self, bg=BG)
        header.pack(fill='x', padx=16, pady=(14, 10))
        picture = self.photo('header', PORT_ICON, 72) if PORT_ICON.exists() else None
        tk.Label(header, image=picture or '', bg=BG).pack(side='left')
        text = tk.Frame(header, bg=BG)
        text.pack(side='left', padx=14)
        self.header_title = tk.Label(text, text=APP_NAME.upper(), bg=BG, fg=ACCENT, font=('Segoe UI', 22, 'bold'))
        self.header_title.pack(anchor='w')
        self.header_sub = tk.Label(text, text='', bg=BG, fg=MUTED, font=('Segoe UI', 10))
        self.header_sub.pack(anchor='w')

    def build_game_picker(self):
        """One button per game."""
        row = tk.Frame(self, bg=BG)
        row.pack(fill='x', padx=16, pady=(0, 10))
        self.picker = {}
        for i, (key, name, _, _) in enumerate(GAMES):
            button = tk.Radiobutton(row, text=name, value=key, variable=self.selected, indicatoron=False,
                                    command=self.choose_game, anchor='center', padx=10, pady=8,
                                    bg=PANEL, fg=TEXT, selectcolor=FIELD, activebackground=FIELD,
                                    activeforeground=ACCENT, relief='flat', bd=0, highlightthickness=2,
                                    font=('Segoe UI', 10, 'bold'), cursor='hand2')
            button.grid(row=0, column=i, sticky='ew', padx=(0 if i == 0 else 8, 0))
            row.columnconfigure(i, weight=1, uniform='games')
            self.picker[key] = button

    def refresh_picker(self):
        for key, button in self.picker.items():
            chosen = key == self.selected.get()
            button.configure(fg=ACCENT if chosen else TEXT, highlightbackground=ACCENT if chosen else PANEL,
                             highlightcolor=ACCENT)

    def choose_game(self):
        if self.process and self.process.poll() is None:
            self.selected.set(self.config_data['selected'])  # (one game at a time)
            return
        key = self.selected.get()
        self.config_data['selected'] = key
        ini = read_ini(ini_path(key))  # the game's own saved keys and display settings, if it has any yet
        if ini:
            self.load_settings(ini)
        self.game_var.set(self.config_data['games'].get(key, ''))  # refresh_game follows (trace)
        self.refresh_picker()

    @staticmethod
    def window_choice(ini):
        if ini.get('remember_window', '0') == '1':
            return WINDOW_REMEMBER
        size = parse_size(ini.get('window_size', ''))
        return size_label(*size) if size else size_label(1280, 720)

    @staticmethod
    def fs_choice(ini):
        size = parse_size(ini.get('fullscreen_resolution', ''))
        return size_label(*size) if size else FS_DESKTOP

    def load_settings(self, ini):
        self.display_var.set(dict(DISPLAY_MODES).get(ini.get('fullscreen', '0'), DISPLAY_MODES[0][1]))
        self.window_size_var.set(self.window_choice(ini))
        self.fs_res_var.set(self.fs_choice(ini))
        self.renderer_var.set(dict(RENDERERS).get(ini.get('renderer', 'auto'), RENDERERS[0][1]))
        self.fps_var.set(dict(FPS_CORNERS).get(ini.get('show_fps', 'off'), FPS_CORNERS[0][1]))
        self.prompts_var.set(dict(PROMPTS).get(ini.get('prompts', 'auto'), PROMPTS[0][1]))
        for slot, var in self.keys.items():
            value = ini.get(f'bind_key_{slot}', '')
            var.set('' if value == KEY_DEFAULTS[slot] else value)
        if self.key_buttons:
            self.refresh_keys()

    def tab(self, title):
        frame = ttk.Frame(self.notebook, padding=18)
        self.notebook.add(frame, text=title)
        return frame

    def row(self, parent, label, widget_factory, help_text=None):
        frame = ttk.Frame(parent)
        frame.pack(fill='x', pady=5)
        ttk.Label(frame, text=label, style='Panel.TLabel', width=26).pack(side='left')
        widget = widget_factory(frame)
        widget.pack(side='left', fill='x', expand=True)
        if help_text:
            ttk.Label(parent, text=help_text, style='Muted.TLabel', wraplength=680, justify='left').pack(anchor='w')
        return widget

    key_buttons = {}

    # ---- tabs ---------------------------------------------------------------------------------
    def build_game_tab(self):
        t = self.tab('  Játék  ')
        self.folder_title = ttk.Label(t, text='Játékmappa', style='Section.TLabel')
        self.folder_title.pack(anchor='w')
        line = ttk.Frame(t)
        line.pack(fill='x', pady=6)
        tk.Entry(line, textvariable=self.game_var, bg=FIELD, fg=TEXT, insertbackground=TEXT, relief='flat',
                 font=('Segoe UI', 10)).pack(side='left', fill='x', expand=True, ipady=5)
        ttk.Button(line, text='Tallózás…', command=self.browse).pack(side='left', padx=(8, 0))
        self.game_info = ttk.Label(t, text='', style='Panel.TLabel', wraplength=700, justify='left')
        self.game_info.pack(anchor='w', pady=(4, 14))
        ttk.Label(t, text='A mappa a játék saját, Switch-ről kimentett fájljai: benne az exefs és a romfs mappa (a '
                          'frissítéssel összefésülve). Mindhárom játéknak saját mappája és mentései vannak; a port a '
                          'játékmappába semmit nem ír, a mentések és a beállítások a user mappába kerülnek.',
                  style='Muted.TLabel', wraplength=700, justify='left').pack(anchor='w')
        ttk.Label(t, text='Mentések és parancsikon', style='Section.TLabel').pack(anchor='w', pady=(20, 4))
        buttons = ttk.Frame(t)
        buttons.pack(anchor='w', pady=4)
        ttk.Button(buttons, text='Mentések mappája', command=lambda: self.open_folder(user_dir(self.selected.get()))).pack(side='left')
        ttk.Button(buttons, text='Asztali parancsikon', command=self.make_shortcut).pack(side='left', padx=8)
        ttk.Checkbutton(t, text='Launcher elrejtése játék közben', variable=self.hide_var).pack(anchor='w', pady=(16, 0))
        # Anthology: Map-Atlas, the Cheats menu and the accomplishments open with achievements (a bit mask in the save),
        # the Gallery and the Bonus Jukebox with the game's hidden code (larecomp.ini unlock_extras: see unlock_extras)
        self.extras = ttk.Frame(t)
        ttk.Label(self.extras, text='Extrák', style='Section.TLabel').pack(anchor='w', pady=(20, 4))
        line = ttk.Frame(self.extras)
        line.pack(anchor='w', pady=4)
        ttk.Button(line, text='Minden extra feloldása', command=self.unlock_extras).pack(side='left')
        ttk.Button(line, text='Visszaállítás', command=self.restore_extras).pack(side='left', padx=8)
        self.extras_info = ttk.Label(self.extras, text='', style='Muted.TLabel', wraplength=700, justify='left')
        self.extras_info.pack(anchor='w')

    def build_display_tab(self):
        t = self.tab('  Kép  ')
        ttk.Label(t, text='Megjelenítés', style='Section.TLabel').pack(anchor='w', pady=(0, 6))
        self.row(t, 'Megjelenítési mód', lambda p: ttk.Combobox(p, textvariable=self.display_var, state='readonly',
                                                                  values=[n for _, n in DISPLAY_MODES]),
                 'Játék közben az F11 vagy az Alt+Enter vált az ablak és a teljes képernyő között.')
        desktop, modes = display_modes()
        fits = [s for s in WINDOW_SIZES if not desktop or (s[0] <= desktop[0] and s[1] <= desktop[1])]
        window_values = [size_label(*s) for s in fits] + [WINDOW_REMEMBER]
        if self.window_size_var.get() not in window_values:  # (a size saved by hand, or a bigger screen before)
            window_values.insert(0, self.window_size_var.get())
        self.row(t, 'Ablakméret', lambda p: ttk.Combobox(p, textvariable=self.window_size_var, state='readonly',
                                                           values=window_values),
                 'Az ablak mérete induláskor (játék közben az ablak széle húzással is átméretezhető).')
        fs_values = [FS_DESKTOP] + [size_label(*s) for s in modes if s != desktop]
        if self.fs_res_var.get() not in fs_values:
            fs_values.append(self.fs_res_var.get())
        self.row(t, 'Teljes képernyős felbontás', lambda p: ttk.Combobox(p, textvariable=self.fs_res_var,
                                                                         state='readonly', values=fs_values),
                 'Kisebb felbontáson a monitor átvált (gyengébb gépen gyorsabb, de életlenebb). Az asztali '
                 'felbontás a legélesebb, és nem villan át a kép váltáskor.')
        self.row(t, '60 Hz teljes képernyőn', lambda p: ttk.Checkbutton(
            p, variable=self.refresh_var, text='A monitor átváltása 60 Hz-re (100/144 Hz-es monitoron egyenletesebb)'))
        self.row(t, 'Megjelenítő', lambda p: ttk.Combobox(p, textvariable=self.renderer_var, state='readonly',
                                                            values=[n for _, n in RENDERERS]),
                 'Ha a játék nem indul el vagy hibás a kép, próbáld a másikat.')
        self.row(t, 'Szoftveres megjelenítés', lambda p: ttk.Combobox(p, textvariable=self.software_var, state='readonly',
                                                                        values=[n for _, n in SOFTWARE_GPU]),
                 'Régi gépeken, ahol a videokártya nem tudja a Vulkan 1.3-at: a processzor rajzol (Vulkan '
                 'megjelenítővel), fél felbontásban.')
        self.row(t, 'FPS-számláló', lambda p: ttk.Combobox(p, textvariable=self.fps_var, state='readonly',
                                                             values=[n for _, n in FPS_CORNERS]),
                 'Csak a Vulkan megjelenítővel látszik.')
        ttk.Label(t, text='Hang', style='Section.TLabel').pack(anchor='w', pady=(18, 6))
        frame = ttk.Frame(t)
        frame.pack(fill='x', pady=5)
        ttk.Label(frame, text='Hangerő', style='Panel.TLabel', width=26).pack(side='left')
        value = ttk.Label(frame, text='', style='Panel.TLabel', width=5)
        scale = ttk.Scale(frame, from_=0, to=100, orient='horizontal',
                          command=lambda v: (self.volume_var.set(int(float(v))), value.configure(text=f'{int(float(v))}%')))
        scale.set(self.volume_var.get())
        scale.pack(side='left', fill='x', expand=True)
        value.pack(side='left', padx=(8, 0))
        value.configure(text=f'{self.volume_var.get()}%')

    def build_controls_tab(self):
        t = self.tab('  Irányítás  ')
        ttk.Label(t, text='Kontroller', style='Section.TLabel').pack(anchor='w')
        ttk.Label(t, text='Az Xbox-, PlayStation- és Switch-kontrollerek maguktól működnek, a Switch gombjainak '
                          'helyén (a jobb oldali gomb az A, a lenti a B).', style='Muted.TLabel', wraplength=700,
                  justify='left').pack(anchor='w', pady=(2, 6))
        self.row(t, 'Gombikonok a játékban', lambda p: ttk.Combobox(p, textvariable=self.prompts_var, state='readonly',
                                                                     values=[n for _, n in PROMPTS]),
                 'A játék saját Switch-, Xbox- és PlayStation-ikonjai közül; automatikusan az indításkor csatlakoztatott '
                 'kontrolleré (ha nincs, a Switch-é). Az ikon mindig azt a gombot mutatja, amelyiket meg kell nyomni.')
        ttk.Frame(t, height=10).pack()
        ttk.Label(t, text='Billentyűzet', style='Section.TLabel').pack(anchor='w', pady=(0, 2))
        ttk.Label(t, text='Kattints egy gombra, majd nyomd le a billentyűt (Esc: mégse). Üres = alapértelmezett.',
                  style='Muted.TLabel', wraplength=700).pack(anchor='w')
        grid = ttk.Frame(t)
        grid.pack(fill='x', pady=8)
        for i, (slot, label, default) in enumerate(KEY_BUTTONS):
            r, c = divmod(i, 2)
            ttk.Label(grid, text=label, style='Panel.TLabel').grid(row=r, column=c * 2, sticky='w',
                                                                  padx=(0 if c == 0 else 24, 8), pady=2)
            b = ttk.Button(grid, width=16, command=lambda s=slot: self.capture_key(s))
            b.grid(row=r, column=c * 2 + 1, sticky='w', pady=2)
            self.key_buttons[slot] = (b, default)
        grid.columnconfigure(0, weight=1)
        grid.columnconfigure(2, weight=1)
        ttk.Button(t, text='Alapértelmezett billentyűk', command=self.reset_keys).pack(anchor='w', pady=(6, 0))
        self.refresh_keys()
        self.bind('<KeyPress>', self.on_key)

    def build_log_tab(self):
        t = self.tab('  Napló  ')
        self.log_tab = t
        self.log = tk.Text(t, bg='#0f1115', fg='#c8ccd4', insertbackground=TEXT, relief='flat',
                           font=('Consolas', 9), wrap='none', state='disabled', height=20)
        scroll = ttk.Scrollbar(t, command=self.log.yview)
        self.log.configure(yscrollcommand=scroll.set)
        scroll.pack(side='right', fill='y')
        self.log.pack(fill='both', expand=True)
        self.log.tag_configure('stop', foreground=RED)
        self.log.tag_configure('info', foreground=ACCENT)

    def build_footer(self):
        footer = tk.Frame(self, bg=BG)
        footer.pack(fill='x', padx=16, pady=(0, 14))
        tk.Label(footer, textvariable=self.status_var, bg=BG, fg=MUTED, font=('Segoe UI', 10), anchor='w',
                 justify='left', wraplength=520).pack(side='left', fill='x', expand=True)
        self.stop_button = ttk.Button(footer, text='LEÁLLÍTÁS', style='Stop.TButton', command=self.stop)
        self.play_button = ttk.Button(footer, text='▶  INDÍTÁS', style='Play.TButton', command=self.play)
        self.play_button.pack(side='right')

    # ---- game folder ---------------------------------------------------------------------------
    def browse(self):
        start = self.game_var.get().strip().strip('"')
        if not start or not Path(start).is_dir():
            start = str(GAME_ROOT) if GAME_ROOT.is_dir() else None
        folder = filedialog.askdirectory(title=f'{GAME_NAMES[self.selected.get()]} mappa (exefs és romfs)',
                                         initialdir=start)
        if folder:
            self.game_var.set(str(game_root(folder)))

    def current_folder(self):
        return game_root(self.game_var.get().strip().strip('"'))

    def check_game(self):
        """(ok, message) for the chosen folder."""
        if not GAME_EXE.exists():
            return False, f'Hiányzik a port: {GAME_EXE}'
        key = self.selected.get()
        name = GAME_NAMES[key]
        game = self.current_folder()
        if not self.game_var.get().strip():
            return False, f'Válaszd ki a(z) {name} mappáját.'
        main = game / 'exefs' / 'main'
        if not main.is_file():
            if game == default_folder(key):
                return False, (f'Másold ide a játék exefs és romfs mappáját: {game}, '
                               'vagy válassz másik mappát a Tallózással.')
            return False, f'Nincs exefs\\main ebben a mappában: {game}'
        if not (game / 'romfs').is_dir():
            return False, f'Hiányzik a romfs mappa: {game / "romfs"}'
        found = nso_build_id(main)
        if not found:
            return False, 'Az exefs\\main nem Switch-es programfájl (NSO), vagy sérült.'
        if found not in GAME_BUILDS[key]:
            other = BUILD_GAME.get(found)
            if other:
                return False, f'Ez nem a(z) {name}, hanem a(z) {GAME_NAMES[other]} mappája.'
            return False, (f'Ez a játék más verziója (build id {found}), a port a(z) {", ".join(GAME_BUILDS[key])} '
                           'verzióból készült. Telepítsd a játékra a legújabb frissítést, és mentsd ki újra.')
        if not game_library(found):
            return False, f'Ehhez a verzióhoz nincs lefordított játékkód: {BIN_DIR / f"turgame_{found}.dll"}'
        return True, f'{name} · build id {found}'

    def refresh_game(self):
        ok, message = self.check_game()
        key = self.selected.get()
        if ok and self.config_data['games'].get(key) != str(self.current_folder()):
            self.config_data['games'][key] = str(self.current_folder())
            try:
                save_config(self.config_data)
            except OSError:
                pass
        self.folder_title.configure(text=f'Játékmappa: {GAME_NAMES[key]}')
        self.header_title.configure(text=GAME_NAMES[key].upper())
        self.game_info.configure(text=('✔  ' if ok else '✖  ') + message, foreground=GREEN if ok else RED)
        self.header_sub.configure(text='Natív PC port a Switch-es kiadásból' + (f' · {message.split(" · ", 1)[1]}' if ok else ''))
        self.play_button.state(['!disabled'] if ok else ['disabled'])
        self.status_var.set('Készen áll.' if ok else message)
        self.refresh_extras()

    # ---- extras (Turrican Anthology) -------------------------------------------------------------
    # The Anthology's achievements are one bit each in a 64-bit mask, the u64 at offset 0x10 of its save (saveglobal,
    # "CATT"): all bits set opens Map-Atlas, the Cheats menu and every accomplishment. The Gallery and the Bonus
    # Jukebox open with the game's hidden code instead: larecomp.ini unlock_extras = 1 (runtime/hle/cheats.c).
    EXTRAS_OFFSET = 0x10
    EXTRAS_GAMES = ('anthology_1', 'anthology_2')

    def save_file(self, key):
        return user_dir(key) / 'save' / 'save_0' / 'saveglobal'

    def game_running(self):
        return self.process is not None and self.process.poll() is None

    def refresh_extras(self):
        key = self.selected.get()
        if key not in self.EXTRAS_GAMES:
            self.extras.pack_forget()
            return
        self.extras.pack(anchor='w', fill='x')
        save = self.save_file(key)
        try:
            data = save.read_bytes()
        except OSError:
            data = b''
        unlocked_ini = read_ini(ini_path(key)).get('unlock_extras', '0') == '1'
        if data[:4] != b'CATT' or len(data) < self.EXTRAS_OFFSET + 8:
            text = ('Még nincs mentés: indítsd el egyszer a játékot (a nyelvválasztóig elég), utána oldható fel a '
                    'Gallery, a Bonus Jukebox, a Map-Atlas, a Cheats menü és minden achievement.')
        else:
            mask = int.from_bytes(data[self.EXTRAS_OFFSET:self.EXTRAS_OFFSET + 8], 'little')
            if mask == (1 << 64) - 1 and unlocked_ini:
                text = '✔ Minden extra fel van oldva.'
            else:
                text = (f'Megszerzett achievementek: {bin(mask).count("1")}. A „Minden extra feloldása” megnyitja a '
                        'Gallery-t, a Bonus Jukeboxot, a Map-Atlast és a Cheats menüt, az achievementek pedig '
                        'megszerzettnek látszanak.')
            if save.with_name('saveglobal.before-unlock').exists():
                text += '  A feloldás előtti mentés megvan (Visszaállítás).'
        self.extras_info.configure(text=text)

    def unlock_extras(self):
        key = self.selected.get()
        if self.game_running():
            messagebox.showinfo(APP_NAME, 'Előbb zárd be a játékot: futás közben a játék felülírná a mentést.')
            return
        save = self.save_file(key)
        try:
            data = bytearray(save.read_bytes())
        except OSError:
            data = bytearray()
        if data[:4] != b'CATT' or len(data) < self.EXTRAS_OFFSET + 8:
            messagebox.showinfo(APP_NAME, 'Még nincs mentés. Indítsd el egyszer a játékot, utána próbáld újra.')
            return
        backup = save.with_name('saveglobal.before-unlock')
        if not backup.exists():
            shutil.copyfile(save, backup)
        data[self.EXTRAS_OFFSET:self.EXTRAS_OFFSET + 8] = b'\xff' * 8
        save.write_bytes(bytes(data))
        write_ini(ini_path(key), {'unlock_extras': '1'})
        self.refresh_extras()
        self.status_var.set(f'{GAME_NAMES[key]}: minden extra feloldva.')

    def restore_extras(self):
        key = self.selected.get()
        if self.game_running():
            messagebox.showinfo(APP_NAME, 'Előbb zárd be a játékot.')
            return
        save = self.save_file(key)
        backup = save.with_name('saveglobal.before-unlock')
        if not backup.exists() and read_ini(ini_path(key)).get('unlock_extras', '0') != '1':
            messagebox.showinfo(APP_NAME, 'Nincs feloldás, nincs mit visszaállítani.')
            return
        if not messagebox.askyesno(APP_NAME, 'Visszaállítod a feloldás előtti állapotot? A mentés a feloldás előtti '
                                             'lesz: az azóta szerzett achievementek és a játékban mentett '
                                             'beállítások is visszaállnak.'):
            return
        if backup.exists():
            shutil.copyfile(backup, save)
            backup.unlink()
        write_ini(ini_path(key), {'unlock_extras': '0'})
        self.refresh_extras()
        self.status_var.set(f'{GAME_NAMES[key]}: a feloldás előtti állapot visszaállítva.')

    def open_folder(self, folder):
        Path(folder).mkdir(parents=True, exist_ok=True)
        os.startfile(folder)  # noqa: S606  (Explorer on the port's own folder)

    def make_shortcut(self):
        desktop = subprocess.run(['powershell', '-NoProfile', '-Command', "[Environment]::GetFolderPath('Desktop')"],
                                 capture_output=True, text=True, creationflags=NO_WINDOW).stdout.strip()
        if not desktop:
            messagebox.showerror('Parancsikon', 'Nem található az asztal mappája.')
            return
        link = Path(desktop) / f'{GAME_NAMES[self.selected.get()]}.lnk'
        script = ("$s=(New-Object -ComObject WScript.Shell).CreateShortcut($env:T_LINK);"
                  "$s.TargetPath=$env:T_TARGET;if($env:T_ARGS){$s.Arguments=$env:T_ARGS};"
                  "$s.WorkingDirectory=$env:T_DIR;if($env:T_ICON){$s.IconLocation=$env:T_ICON};$s.Save()")
        pythonw = Path(sys.executable).with_name('pythonw.exe')
        target = sys.executable if FROZEN else str(pythonw if pythonw.exists() else sys.executable)
        icon = PORT_ICON.with_suffix('.ico')
        env = dict(os.environ, T_LINK=str(link), T_TARGET=target,
                   T_ARGS=(f'--game {self.selected.get()} --play' if FROZEN else
                           f'"{Path(__file__).resolve()}" --game {self.selected.get()} --play'), T_DIR=str(PORT_DIR),
                   T_ICON=sys.executable if FROZEN else (str(icon) if icon.exists() else ''))
        result = subprocess.run(['powershell', '-NoProfile', '-Command', script], env=env,
                                capture_output=True, text=True, creationflags=NO_WINDOW)
        if result.returncode == 0:
            messagebox.showinfo('Parancsikon', f'Kész: {link}')
        else:
            messagebox.showerror('Parancsikon', result.stderr.strip() or 'Nem sikerült a parancsikon.')

    # ---- controls ------------------------------------------------------------------------------
    def refresh_keys(self):
        for slot, (button, default) in self.key_buttons.items():
            value = self.keys[slot].get()
            button.configure(text='…nyomj egy gombot' if self.capturing == slot else (value or f'{default} (alap)'))

    def capture_key(self, slot):
        self.capturing = None if self.capturing == slot else slot
        self.refresh_keys()

    def on_key(self, event):
        if not self.capturing:
            return
        slot, self.capturing = self.capturing, None
        sym = event.keysym
        if sym != 'Escape':
            key = TK_TO_SDL.get(sym) or (sym.upper() if len(sym) == 1 else
                                         f'Keypad {sym[3:]}' if sym.startswith('KP_') else sym)
            if key in RESERVED_KEYS:
                messagebox.showinfo(APP_NAME, f'A(z) {key} billentyű a játéké (F1 menü, F11 teljes képernyő), '
                                              'válassz másikat.')
            else:
                for other, var in self.keys.items():  # one key, one button: the other one goes back to its default
                    if other != slot and (var.get() or KEY_DEFAULTS[other]) == key:
                        var.set('')
                self.keys[slot].set('' if key == KEY_DEFAULTS[slot] else key)
        self.refresh_keys()

    def reset_keys(self):
        for var in self.keys.values():
            var.set('')
        self.capturing = None
        self.refresh_keys()

    # ---- settings ------------------------------------------------------------------------------
    def save_settings(self):
        pick = lambda pairs, label, default: next((k for k, n in pairs if n == label), default)  # noqa: E731
        updates = {
            'fullscreen': pick(DISPLAY_MODES, self.display_var.get(), '0'),
            'renderer': pick(RENDERERS, self.renderer_var.get(), 'auto'),
            'show_fps': pick(FPS_CORNERS, self.fps_var.get(), 'off'),
            'volume': f'{self.volume_var.get() / 100:.2f}',
            'prompts': pick(PROMPTS, self.prompts_var.get(), 'auto'),
        }
        window = parse_size(self.window_size_var.get())
        if window:
            updates.update(remember_window='0', window_size=f'{window[0]}x{window[1]}')
        else:
            updates['remember_window'] = '1'
        fs = parse_size(self.fs_res_var.get())
        updates['fullscreen_resolution'] = f'{fs[0]}x{fs[1]}' if fs else 'desktop'
        for slot, var in self.keys.items():
            updates[f'bind_key_{slot}'] = var.get() or KEY_DEFAULTS[slot]
        key = self.selected.get()
        write_ini(ini_path(key), updates)
        if self.check_game()[0]:
            self.config_data['games'][key] = str(self.current_folder())
        self.config_data['selected'] = key
        self.config_data.update(software_gpu=pick(SOFTWARE_GPU, self.software_var.get(), 'auto'),
                                refresh_switch=self.refresh_var.get(), hide_while_playing=self.hide_var.get(),
                                geometry=f'{self.winfo_width()}x{self.winfo_height()}')
        save_config(self.config_data)

    # ---- running -------------------------------------------------------------------------------
    def log_line(self, text, tag=None):
        self.log.configure(state='normal')
        self.log.insert('end', text.rstrip('\n') + '\n', tag or ('stop' if 'FATAL' in text else None))
        lines = int(self.log.index('end-1c').split('.')[0])
        if lines > MAX_LOG_LINES:
            self.log.delete('1.0', f'{lines - MAX_LOG_LINES}.0')
        self.log.see('end')
        self.log.configure(state='disabled')

    def pump_log(self):
        try:
            while True:
                item = self.log_queue.get_nowait()
                if isinstance(item, tuple):
                    self.finished(*item)
                else:
                    self.log_line(item)
        except queue.Empty:
            pass
        self.after(100, self.pump_log)

    def game_env(self):
        env = dict(os.environ)
        paths = [str(BIN_DIR)] + ([str(MSYS_BIN)] if MSYS_BIN.is_dir() and not FROZEN else [])
        env['PATH'] = os.pathsep.join(paths + [env.get('PATH', '')])
        env['LARECOMP_DATA_ROOT'] = str(user_dir(self.selected.get()))
        software = self.config_data.get('software_gpu', 'auto')
        if software == 'on':
            env['LARECOMP_SOFTWARE_GPU'] = '1'
        elif software == 'off':
            env['LARECOMP_SOFTWARE_GPU'] = '0'
        if not self.config_data.get('refresh_switch', True):
            env['LARECOMP_REFRESH_SWITCH'] = '0'
        return env

    def play(self):
        ok, message = self.check_game()
        if not ok:
            messagebox.showerror(APP_NAME, message)
            return
        if self.process and self.process.poll() is None:
            return
        self.save_settings()
        self.play_button.state(['disabled'])
        self.notebook.select(self.log_tab)
        self.log.configure(state='normal')
        self.log.delete('1.0', 'end')
        self.log.configure(state='disabled')
        for button in self.picker.values():
            button.configure(state='disabled')
        threading.Thread(target=self.run_game, args=(self.selected.get(), self.current_folder(), self.game_env()),
                         daemon=True).start()

    def run_game(self, key, game, env):
        user = user_dir(key)
        user.mkdir(parents=True, exist_ok=True)
        command = [str(GAME_EXE), str(game)]
        self.log_queue.put(f'== {GAME_NAMES[key]}: indítás ==')
        self.after(0, self.status_var.set, 'A játék fut.')
        self.after(0, self.started)
        try:
            self.process = subprocess.Popen(command, cwd=str(BIN_DIR), env=env, stdin=subprocess.DEVNULL,
                                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                            encoding='utf-8', errors='replace', creationflags=NO_WINDOW)
        except OSError as error:
            self.log_queue.put((f'Nem indult el: {error}', None))
            return
        try:  # the whole output also goes to user\\<game>\\last_run.log (for bug reports)
            log_file = open(user / 'last_run.log', 'w', encoding='utf-8', errors='replace')
        except OSError:
            log_file = None
        for line in self.process.stdout:
            self.log_queue.put(line)
            if log_file:
                log_file.write(line)
        code = self.process.wait()
        message = 'A játék kilépett.' if code == 0 else f'A játék hibával állt le (kód {code}). Részletek a Napló fülön.'
        if log_file:
            log_file.write(f'== {message}\n')
            log_file.close()
        self.log_queue.put((message, code))

    def started(self):
        self.play_button.pack_forget()
        self.stop_button.pack(side='right')
        if self.hide_var.get():
            self.iconify()

    def finished(self, message, code):
        self.process = None
        self.stop_button.pack_forget()
        self.play_button.pack(side='right')
        self.play_button.state(['!disabled'])
        for button in self.picker.values():
            button.configure(state='normal')
        self.status_var.set(message)
        if code not in (0, None):
            self.log_line(message, 'stop')
        # the game may have changed its settings in its own menu: read them back
        ini = read_ini(ini_path(self.selected.get()))
        self.display_var.set(dict(DISPLAY_MODES).get(ini.get('fullscreen', '0'), DISPLAY_MODES[0][1]))
        self.renderer_var.set(dict(RENDERERS).get(ini.get('renderer', 'auto'), RENDERERS[0][1]))
        self.deiconify()
        self.lift()

    def stop(self):
        if self.process and self.process.poll() is None:
            subprocess.run(['taskkill', '/T', '/F', '/PID', str(self.process.pid)], capture_output=True,
                           creationflags=NO_WINDOW)

    def on_close(self):
        if self.process and self.process.poll() is None and \
                not messagebox.askyesno(APP_NAME, 'A játék fut. Leállítod és kilépsz?'):
            return
        self.stop()
        try:
            self.save_settings()
        except OSError:
            pass
        self.destroy()


_instance_mutex = None


def already_running():
    """One launcher per folder; the running one's window comes forward."""
    global _instance_mutex
    try:
        kernel32, user32 = ctypes.windll.kernel32, ctypes.windll.user32
        kernel32.CreateMutexW.restype = ctypes.c_void_p
        name = 'Local\\TurricanCollectionSwitchLauncher-' + hashlib.sha1(str(PORT_DIR).lower().encode()).hexdigest()[:16]
        _instance_mutex = kernel32.CreateMutexW(None, False, name)
        if kernel32.GetLastError() != 183:  # ERROR_ALREADY_EXISTS
            return False
        window = user32.FindWindowW(None, APP_NAME)
        if window:
            user32.ShowWindow(window, 9)  # SW_RESTORE
            user32.SetForegroundWindow(window)
        return True
    except (AttributeError, OSError):
        return False


def main():
    if already_running():
        sys.exit(0)
    try:
        ctypes.windll.shcore.SetProcessDpiAwareness(1)
        ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID('turrican.collection.switch.launcher')
    except (AttributeError, OSError):
        pass
    Launcher().mainloop()


if __name__ == '__main__':
    main()
