import sys
import tempfile
import threading
import time
from pathlib import Path
from flat_explorer import Browser, browse, values, tk

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    for name in ("top.txt", "A/same.txt", "工程/same.txt", "B/C/deep.txt", "D/1.txt", "D/2.txt"):
        path = root / name
        path.parent.mkdir(exist_ok=True, parents=True)
        path.write_text(name, encoding="utf-8")
    (root / "empty").mkdir()
    def view(mode, limit=1):
        errors = []
        rows = list(browse(root, mode, limit, threading.Event(), errors))
        assert not errors
        assert all(len(values(row, root)) == 5 for row in rows)
        return {r[0].relative_to(root).as_posix() for r in rows}
    assert view(0) == {"top.txt", "A", "工程", "B", "D", "empty"}
    assert view(1) == {"top.txt", "A/same.txt", "工程/same.txt", "B/C", "D/1.txt", "D/2.txt"}
    assert view(2) == view(1, 2) == {"top.txt", "A/same.txt", "工程/same.txt", "B/C/deep.txt", "D/1.txt", "D/2.txt"}
    assert view(3) == {"top.txt", "A/same.txt", "工程/same.txt", "B", "D", "empty"}
    assert view(3, 2) == (view(3) - {"D"}) | {"D/1.txt", "D/2.txt"}
    stop = threading.Event()
    stop.set()
    assert not list(browse(root, 2, 1, stop, []))
    if sys.platform == "win32":
        window = tk.Tk()
        browser = Browser(window)
        def fail(*args):
            raise args[1]
        window.report_callback_exception = fail
        def wait(count):
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                window.update()
                if browser.note == "Ready" and len(browser.list.get_children()) == count:
                    return
                time.sleep(.01)
            raise AssertionError(browser.note)
        browser.go(root)
        wait(6)
        browser.mode.current(2)
        browser.change()
        wait(6)
        browser.search.insert(0, "SAME")
        browser.render()
        wait(2)
        browser.order(3)
        browser.go(root / "A")
        wait(1)
        browser.prev.invoke()
        wait(6)
        browser.close()
    try:
        (root / "loop").symlink_to(root, target_is_directory=True)
    except OSError:
        pass
    else:
        errors = []
        assert len(list(browse(root, 2, 1, threading.Event(), errors))) == 6 and errors
    for path in root.rglob("*.txt"):
        assert path.read_text(encoding="utf-8") == path.relative_to(root).as_posix()
print("Flat Explorer tests passed")
