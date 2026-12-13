"""Optional end-to-end test of the offline archive with Playwright."""
import argparse
from pathlib import Path

from playwright.sync_api import sync_playwright


def run(browser, path, width, height, shots):
    page = browser.new_page(viewport={"width": width, "height": height}, offline=True)
    errors = []
    page.on("pageerror", lambda error: errors.append(str(error)))
    page.on("request", lambda request: errors.append(request.url) if request.url.startswith("http") else None)
    page.goto(path.as_uri())
    for route in ("load", "device", "cloud", "forecast", "architecture"):
        page.locator(f'nav a[href="#{route}"]').click()
        page.wait_for_selector(f'nav a[href="#{route}"][aria-current]')
        page.evaluate("window.scrollTo(0,0)")
        assert page.evaluate("document.documentElement.scrollWidth <= innerWidth"), (width, route)
        if route == "load":
            assert "3,000 / 3,000" in page.inner_text("#comparison")
            assert "2,999" in page.inner_text(".note")
            page.select_option("#trial", "1")
            assert "600 / 600" in page.inner_text("#comparison")
            assert "no internal deadline misses" in page.inner_text(".note")
            page.click("#logs")
            assert "repeat run 4" in page.inner_text("#logtext")
            page.keyboard.press("Escape")
            page.select_option("#trial", "-1")
            page.click("summary")
            assert page.locator("tbody tr").count() == 5
            assert page.evaluate("document.documentElement.scrollWidth <= innerWidth")
            page.click("summary")
        if route in ("device", "forecast"):
            page.click("#play")
            page.wait_for_timeout(440)
            page.click("#play")
            assert page.evaluate("document.querySelector('#seek').valueAsNumber > Number(document.querySelector('#seek').min)")
        if route == "device":
            page.click("#jump")
            assert "Local fallback" in page.inner_text("#serial1")
            assert "Gateway mode" in page.inner_text("#serial0")
            page.locator("#seek").fill("29.8")
            assert "End of excerpt" in page.inner_text("#serial0")
            page.locator("#seek").fill("23.8")
        if route == "cloud":
            assert "374" in page.inner_text(".thirds")
        if route == "forecast":
            page.click('[data-jump="750"]')
            assert "Red" in page.inner_text("#level")
            page.click('[data-jump="450"]')
            assert "Yellow" in page.inner_text("#level")
            page.click('[data-jump="156"]')
            assert "Predictive" in page.inner_text("#level")
            assert "69.6 cm" == page.inner_text("#distance")
        if route == "architecture":
            for i in range(6):
                page.click(f'[data-node="{i}"]')
                assert page.locator(f'[data-node="{i}"]').get_attribute("aria-pressed") == "true"
            page.click('[data-node="2"]')
        if shots:
            page.screenshot(path=shots / f"{route}-{width}.png", full_page=True)
        page.click("#logs")
        assert page.locator("#files option").count() == 6
        page.click("#close")
        assert not errors, errors
    page.close()
    print(f"Passed {width} x {height}, five views, interactions, no network requests.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--channel", help="Installed Chrome or Edge channel, e.g. msedge")
    parser.add_argument("--shots", type=Path, help="Optional screenshot directory")
    args = parser.parse_args()
    with sync_playwright() as pw:
        chromium = pw.chromium.launch(channel=args.channel)
        for size in [(1440, 900), (390, 844), (320, 640), (768, 1024)]:
            run(chromium, Path(__file__).with_name("index.html"), *size, args.shots)
        chromium.close()
