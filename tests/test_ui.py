"""Browser integration tests with a simulated API, not an ESP32 hardware test."""
import asyncio
import json
import time
from pathlib import Path
from urllib.parse import parse_qs
from playwright.async_api import async_playwright, expect

ROOT = Path(__file__).resolve().parents[1]


async def main():
    async with async_playwright() as p:
        browser = await p.chromium.launch()
        page = await browser.new_page(viewport={"width": 390, "height": 844}, device_scale_factor=1)
        errors, calls = [], []
        page.on("pageerror", lambda err: errors.append(str(err)))
        model = dict(color="#FFAA46", brightness=40, on=True, saved=True, storageOk=True, maxOutput=128)
        fault = {"offline": False, "storage": False, "delay": 0, "changed": 0}

        async def handle(route):
            request = route.request
            if request.url.endswith("/api/state"):
                if fault["offline"]:
                    await route.abort()
                    return
                if time.monotonic() - fault["changed"] > 1 and not fault["storage"] and model.get("savePolicy") != "none":
                    model["saved"] = True
                await route.fulfill(json=model)
            elif request.url.endswith("/api/light"):
                if fault["offline"]:
                    await route.abort()
                    return
                data = {k: v[0] for k, v in parse_qs(request.post_data).items()}
                calls.append(data)
                await asyncio.sleep(fault["delay"])
                model.update(color=data["color"].upper(), brightness=int(data["brightness"]), on=data["on"] == "1", advanced=False, savePolicy="auto",
                             saved=data["save"] == "1" and not fault["storage"], storageOk=not fault["storage"])
                fault["changed"] = time.monotonic()
                await route.fulfill(status=503 if fault["storage"] and data["save"] == "1" else 200, json=model)
            elif request.url.endswith("/"):
                await route.fulfill(content_type="text/html", body=(ROOT / "web/index.html").read_text(encoding="utf-8"))
            else:
                await route.fulfill(status=404, body="")

        await page.route("http://xlightbox.test/**", handle)
        await page.goto("http://xlightbox.test/")
        await expect(page.locator("#save")).to_be_enabled()
        await expect(page.locator("#color")).to_have_value("#ffaa46")
        await expect(page.locator("#brightness")).to_have_value("40")
        await expect(page.locator("#status")).to_contain_text("已儲存")
        assert await page.evaluate("document.documentElement.scrollWidth <= innerWidth")
        (ROOT / "docs/images").mkdir(parents=True, exist_ok=True)
        await page.screenshot(path=str(ROOT / "docs/images/control-page.png"), full_page=True)
        print("PASS: mobile load, stored state, no overflow")

        await page.get_by_role("button", name="晴藍").click()
        await expect(page.locator("#hex")).to_have_text("#55AAFF")
        await expect(page.locator("#status")).to_contain_text("已儲存", timeout=7000)
        assert model["color"] == "#55AAFF"
        print("PASS: preset, immediate update and autosave status")

        before_drag = len(calls)
        for value in range(15, 40):
            await page.locator("#brightness").fill(str(value))
            await page.wait_for_timeout(25)
        assert len(calls) >= before_drag + 2, "Continuous drag did not send live updates"
        await expect(page.locator("#status")).to_contain_text("已儲存", timeout=7000)
        print("PASS: continuous slider drag sends live updates")

        # Exercise in-flight request + latest-value queue under slow responses.
        fault["delay"] = 0.4
        await page.locator("#brightness").fill("10")
        await page.wait_for_timeout(150)
        for value in (20, 60, 81, 37):
            await page.locator("#brightness").fill(str(value))
        await page.locator("#save").click()
        await expect(page.locator("#status")).to_contain_text("已儲存", timeout=7000)
        assert model["brightness"] == 37 and calls[-1]["save"] == "1"
        assert calls[-1]["brightness"] == "37"
        fault["delay"] = 0
        print("PASS: fast slider changes with slow network preserve latest saved value")

        await page.locator("#power").click()
        await page.locator("#save").click()
        await expect(page.locator("#status")).to_contain_text("已儲存")
        await page.reload()
        await expect(page.locator("#power")).to_have_attribute("aria-pressed", "false")
        await expect(page.locator("#brightness")).to_have_value("37")
        print("PASS: off state restored on page reload")

        fault["offline"] = True
        await page.get_by_role("button", name="玫瑰").click()
        await expect(page.locator("#status")).to_contain_text("連線中斷")
        await expect(page.locator("#status")).to_have_attribute("data-error", "true")
        fault["offline"] = False
        await expect(page.locator("#status")).to_contain_text("已儲存", timeout=10000)
        assert model["color"] == "#FF6699"
        print("PASS: offline indication and queued update retry")

        fault["storage"] = True
        await page.locator("#save").click()
        await expect(page.locator("#status")).to_contain_text("儲存失敗")
        await expect(page.locator("#status")).to_have_attribute("data-error", "true")
        fault["storage"] = False
        await page.locator("#defaults").click()
        await expect(page.locator("#status")).to_contain_text("已儲存")
        assert model["color"] == "#FFAA46" and model["brightness"] == 40 and model["on"]
        print("PASS: storage failure is visible; restore warm defaults")

        model.update(color="#123456", brightness=25, on=True, saved=True)
        await expect(page.locator("#color")).to_have_value("#123456", timeout=5000)
        print("PASS: idle page syncs another client's update")

        model.update(advanced=True, saved=False, savePolicy="none")
        await expect(page.locator("#modeHint")).to_be_visible(timeout=5000)
        await expect(page.locator("#status")).to_contain_text("App 暫存預覽")
        await page.get_by_role("button", name="暖黃", exact=True).click()
        await expect(page.locator("#modeHint")).to_be_hidden(timeout=5000)
        print("PASS: advanced API state shows takeover warning; legacy action clears it")

        fault["offline"] = True
        await page.reload()
        await expect(page.locator("#save")).to_be_disabled()
        await expect(page.locator("#status")).to_contain_text("無法連接")
        fault["offline"] = False
        await expect(page.locator("#save")).to_be_enabled(timeout=7000)
        assert not errors, errors
        print("PASS: failed initial load recovers; no JavaScript errors")
        await browser.close()


if __name__ == "__main__":
    asyncio.run(main())
