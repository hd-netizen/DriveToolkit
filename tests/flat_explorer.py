# SPDX-License-Identifier: GPL-3.0-or-later
"""Browse a live directory with virtual flattening. No inventory required."""
import os
import queue
import stat
import subprocess
import threading
import tkinter as tk
from datetime import datetime
from pathlib import Path
from tkinter import ttk, filedialog, messagebox

MODES = ("Normal folders", "Flatten levels", "All files", "Small folders")
COLUMNS = ("Name", "Folder", "Type", "Size", "Modified")


def read_folder(folder, stop, errors, *, required=False):
    rows = []
    try:
        with os.scandir(folder) as entries:
            for entry in entries:
                if stop.is_set():
                    break
                try:
                    info = entry.stat(follow_symlinks=False)
                    if entry.is_symlink() or getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
                        errors.append(entry.path)
                        continue
                    directory = stat.S_ISDIR(info.st_mode)
                    if directory or stat.S_ISREG(info.st_mode):
                        rows.append((Path(entry.path), directory, info.st_size, info.st_mtime))
                except OSError:
                    errors.append(entry.path)
    except OSError:
        if required:
            raise
        errors.append(str(folder))
    return rows


def browse(root, mode, limit, stop, errors):
    """Small folders collapse only when they are nonempty leaves."""
    pending = [(root, 0)]
    while pending and not stop.is_set():
        folder, depth = pending.pop()
        for row in read_folder(folder, stop, errors, required=depth == 0):
            if stop.is_set():
                return
            path, directory, _, _ = row
            if directory:
                if mode == 2 or (mode == 1 and depth < limit):
                    pending.append((path, depth + 1))
                    continue
                if mode == 3:
                    before = len(errors)
                    children = read_folder(path, stop, errors)
                    if (len(errors) == before and 0 < len(children) <= limit
                            and not any(child[1] for child in children)):
                        yield from children
                        continue
            yield row


def values(row, root):
    path, directory, size, modified = row
    kind = "Folder" if directory else (path.suffix[1:].upper() or "File")
    try:
        stamp = datetime.fromtimestamp(modified).strftime("%Y-%m-%d %H:%M")
    except (OSError, OverflowError, ValueError):
        stamp = ""
    return (path.name, str(path.parent.relative_to(root)), kind,
            "" if directory else f"{size:,} B", stamp)


class Browser:
    def __init__(self, window):
        self.window = window
        window.title("Flat Explorer  ·  DriveToolkit")
        window.geometry("1080x660")
        window.minsize(790, 430)
        window.columnconfigure(0, weight=1)
        window.rowconfigure(2, weight=1)
        style = ttk.Style()
        if "vista" in style.theme_names():
            style.theme_use("vista")
        style.configure("Treeview", rowheight=28, font=("Segoe UI", 10))
        style.configure("Treeview.Heading", font=("Segoe UI", 10, "bold"))
        self.root = None
        self.back, self.forward = [], []
        self.rows = {}
        self.stop = threading.Event()
        self.sort, self.reverse = 0, False
        self.filter_job = None
        self.render_job = None
        self.note = "Choose a folder to start."
        top = ttk.Frame(window, padding=(12, 12, 12, 4))
        top.grid(sticky="ew")
        top.columnconfigure(3, weight=1)
        self.prev = ttk.Button(top, text="Back", width=7, command=lambda: self.travel(self.back, self.forward))
        self.next = ttk.Button(top, text="Forward", width=9, command=lambda: self.travel(self.forward, self.back))
        self.up = ttk.Button(top, text="Up", width=5, command=lambda: self.go(self.root.parent))
        self.address = ttk.Entry(top, font=("Segoe UI", 10))
        self.address.bind("<Return>", lambda e: self.go(Path(self.address.get().strip('"'))))
        for i, widget in enumerate((self.prev, self.next, self.up, self.address,
                ttk.Button(top, text="Browse…", command=self.choose),
                ttk.Button(top, text="Refresh", command=self.refresh))):
            widget.grid(row=0, column=i, sticky="ew", padx=2)
        bar = ttk.Frame(window, padding=(12, 4, 12, 10))
        bar.grid(sticky="ew")
        bar.columnconfigure(4, weight=1)
        self.mode = ttk.Combobox(bar, values=MODES, state="readonly", width=18)
        self.mode.current(0)
        self.mode.bind("<<ComboboxSelected>>", self.change)
        self.limit = ttk.Spinbox(bar, from_=1, to=9999, width=6, command=self.refresh)
        self.limit.set("1")
        self.limit.bind("<FocusOut>", lambda e: self.refresh() if self.limit.get() != getattr(self, "applied", "") else None)
        self.limit.bind("<Return>", lambda e: self.refresh())
        self.unit = ttk.Label(bar, width=13)
        self.search = ttk.Entry(bar)
        self.search.bind("<KeyRelease>", self.filter)
        self.cancel = ttk.Button(bar, text="Stop", command=lambda: self.stop.set())
        for i, widget in enumerate((self.mode, self.limit, self.unit, ttk.Label(bar, text="Search"), self.search, self.cancel)):
            widget.grid(row=0, column=i, padx=4, sticky="ew")
        frame = ttk.Frame(window, padding=(14, 0))
        frame.grid(sticky="nsew")
        frame.rowconfigure(0, weight=1)
        frame.columnconfigure(0, weight=1)
        self.list = tree = ttk.Treeview(frame, columns=COLUMNS, show="headings", selectmode="extended")
        tree.grid(row=0, column=0, sticky="nsew")
        for i, width in enumerate((285, 305, 85, 105, 152)):
            tree.column(i, width=width, minwidth=65, anchor="e" if i == 3 else "w")
            tree.heading(i, text=COLUMNS[i], anchor="w", command=lambda n=i: self.order(n))
        for axis in ("x", "y"):
            scroll = ttk.Scrollbar(frame, orient="horizontal" if axis == "x" else "vertical", command=getattr(tree, axis+"view"))
            scroll.grid(row=int(axis == "x"), column=int(axis == "y"), sticky="ew" if axis == "x" else "ns")
            tree.configure(**{axis+"scrollcommand": scroll.set})
        tree.bind("<Double-1>", lambda e: self.open() if tree.identify_row(e.y) else None)
        tree.bind("<Return>", lambda e: self.open())
        tree.bind("<Control-c>", lambda e: self.copy_paths())
        tree.bind("<Control-a>", lambda e: tree.selection_set(tree.get_children()))
        tree.bind("<<TreeviewSelect>>", lambda e: self.status())
        footer = ttk.Frame(window, padding=12)
        footer.grid(sticky="ew")
        footer.columnconfigure(0, weight=1)
        self.summary = ttk.Label(footer)
        self.summary.grid(row=0, column=0, sticky="w")
        for i, (label, action) in enumerate((("Copy paths", self.copy_paths), ("Show in Explorer", self.reveal), ("Open", self.open)), 1):
            ttk.Button(footer, text=label, command=action).grid(row=0, column=i, padx=3)
        window.bind("<F5>", lambda e: self.refresh())
        window.bind("<Alt-Up>", lambda e: self.up.invoke())
        window.bind("<Alt-Left>", lambda e: self.prev.invoke())
        window.bind("<Alt-Right>", lambda e: self.next.invoke())
        window.bind("<Control-f>", lambda e: self.search.focus_set())
        window.protocol("WM_DELETE_WINDOW", self.close)
        self.change()

    def close(self):
        self.stop.set()
        self.window.destroy()

    def choose(self):
        folder = filedialog.askdirectory(mustexist=True, parent=self.window)
        if folder:
            self.go(Path(folder))

    def travel(self, source, target):
        if source:
            target.append(self.root)
            self.go(source.pop(), False)

    def go(self, root, record=True):
        root = Path(os.path.abspath(root))
        if record and self.root and self.root != root:
            self.back.append(self.root)
            self.forward.clear()
        self.root = root
        self.address.delete(0, "end")
        self.address.insert(0, str(root))
        self.search.delete(0, "end")
        self.refresh()

    def change(self, event=None):
        mode = self.mode.current()
        self.limit.configure(state="normal" if mode in (1, 3) else "disabled")
        self.unit.configure(text={1: "levels", 3: "files or fewer"}.get(mode, ""))
        self.refresh()

    def refresh(self):
        for button, enabled in ((self.prev, self.back), (self.next, self.forward),
                                (self.up, self.root and self.root.parent != self.root), (self.cancel, self.root)):
            button.configure(state="normal" if enabled else "disabled")
        if not self.root:
            self.status()
            return
        try:
            limit = int(self.limit.get())
            if not 1 <= limit <= 9999:
                raise ValueError
        except ValueError:
            self.limit.set("1")
            limit = 1
        self.applied = str(limit)
        self.stop.set()
        self.stop = stop = threading.Event()
        self.rows.clear()
        self.list.selection_remove(*self.list.selection())
        self.note = "Reading…"
        self.render()
        root, mode = self.root, self.mode.current()
        messages = queue.SimpleQueue()

        def scan():
            errors, batch = [], []
            try:
                for row in browse(root, mode, limit, stop, errors):
                    batch.append((row, values(row, root)))
                    if len(batch) == 512:
                        messages.put(batch)
                        batch = []
                messages.put(batch)
                messages.put(("Stopped" if stop.is_set() else "Ready") +
                             (f" · {len(errors)} inaccessible or linked items skipped" if errors else ""))
            except Exception as exc:
                messages.put(str(exc))

        def pump():
            if self.stop is not stop:
                return
            for _ in range(8):
                try:
                    data = messages.get_nowait()
                except queue.Empty:
                    break
                if isinstance(data, str):
                    self.note = data
                    self.cancel.configure(state="disabled")
                    self.render()
                    return
                for item in data:
                    self.rows[str(len(self.rows))] = item
            self.note = f"Reading… {len(self.rows):,} items"
            self.status()
            self.window.after(25, pump)

        threading.Thread(target=scan, daemon=True).start()
        pump()

    def order(self, column):
        self.reverse = column == self.sort and not self.reverse
        self.sort = column
        self.render()

    def filter(self, event):
        if self.filter_job:
            self.window.after_cancel(self.filter_job)
        self.filter_job = self.window.after(180, self.render)

    def render(self):
        if self.render_job:
            self.window.after_cancel(self.render_job)
        tree = self.list
        selected = set(tree.selection())
        tree.delete(*tree.get_children())
        query = self.search.get().casefold()
        column = self.sort
        for i, label in enumerate(COLUMNS):
            tree.heading(i, text=label + ((" ▼" if self.reverse else " ▲") if i == column else ""))
        ids = [key for key, (_, v) in self.rows.items() if query in (v[0]+" "+v[1]).casefold()]
        def sort_key(key):
            row, v = self.rows[key]
            return row[column-1] if column >= 3 else v[column].casefold()
        ids.sort(key=sort_key, reverse=self.reverse)
        ids.sort(key=lambda key: not self.rows[key][0][1])
        self.visible = len(ids)
        def add(start):
            for key in ids[start:start+350]:
                tree.insert("", "end", iid=key, values=self.rows[key][1])
                if key in selected:
                    tree.selection_add(key)
            self.render_job = self.window.after(1, add, start+350) if start+350 < len(ids) else None
            self.status()
        add(0)

    def status(self):
        self.summary.configure(text=f"{getattr(self, 'visible', 0):,} shown · {len(self.list.selection())} selected · {self.note}")

    def copy_paths(self):
        paths = [str(self.rows[key][0][0]) for key in self.list.selection()]
        if paths:
            self.window.clipboard_clear()
            self.window.clipboard_append("\r\n".join(paths))

    def reveal(self):
        for key in self.list.selection():
            path = self.rows[key][0][0]
            subprocess.Popen([str(Path(os.environ["SystemRoot"]) / "explorer.exe"), "/select,", str(path)])
            break

    def open(self):
        for key in self.list.selection():
            path, directory, _, _ = self.rows[key][0]
            if directory:
                self.go(path)
            else:
                try:
                    os.startfile(str(path))
                except OSError as exc:
                    messagebox.showerror("Cannot open file", str(exc))
            break


if __name__ == "__main__":
    import ctypes
    ctypes.windll.user32.SetProcessDPIAware()
    window = tk.Tk()
    browser = Browser(window)
    browser.go(Path.home())
    window.mainloop()
