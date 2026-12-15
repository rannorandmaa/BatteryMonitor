"""Builds demo/index.html: the board's dashboard with sample data, no hardware needed.

Takes the page from include/web_ui.h and inlines tools/demo_board.js, which answers
the dashboard's requests in the browser. Run again after changing the dashboard:

    python tools/make_demo.py
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
START = 'R"HTML('
END = ')HTML"'


def replace_once(text: str, old: str, new: str) -> str:
    if text.count(old) != 1:
        raise SystemExit(f"Expected exactly one {old!r} in the dashboard page")
    return text.replace(old, new)


def main() -> None:
    source = (ROOT / "include" / "web_ui.h").read_text(encoding="utf-8")
    page = source[source.index(START) + len(START):source.rindex(END)]
    board = (ROOT / "tools" / "demo_board.js").read_text(encoding="utf-8")

    page = replace_once(page, "<title>Car battery monitor</title>", "<title>Car battery monitor: demo</title>")
    page = replace_once(
        page,
        '<meta name="description" content="Live voltage, monitoring state and recent logs from the car battery monitor on its local Wi-Fi.">',
        '<meta name="description" content="Demo of the car battery monitor dashboard with sample data: voltage, battery health, engine starts and live view.">',
    )
    page = replace_once(page, '<p id="car-sub" class="sub">On the CarBatteryMonitor Wi-Fi</p>', '<p id="car-sub" class="sub">Demo with sample data</p>')
    # The fake board must be in place before the dashboard script runs.
    head, sep, tail = page.rpartition("<script>")
    if not sep:
        raise SystemExit("Dashboard script not found")
    page = f"{head}<script>\n{board}</script>\n<script>{tail}"

    out = ROOT / "demo" / "index.html"
    out.parent.mkdir(exist_ok=True)
    out.write_text(page, encoding="utf-8", newline="\n")
    print(f"Wrote {out.relative_to(ROOT)} ({len(page.encode('utf-8')) // 1024} KB)")


if __name__ == "__main__":
    main()
