"""Optional Playwright E2E smoke test. Requires an installed Chromium browser."""
from pathlib import Path
import os,tempfile,sys,threading,struct
from playwright.sync_api import sync_playwright,expect
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"tools"))
import mod_wizard
with tempfile.TemporaryDirectory() as t, mod_wizard.server() as http:
    root=Path(t);game=root/"game";resource=game/"Resource";resource.mkdir(parents=True);work=root/"workspace";work.mkdir()
    (resource/"original.dat").write_bytes(b"stock")
    src=resource/"stock.xpac"
    b=bytearray(2048);struct.pack_into("<6I",b,0,0,0,2048,1,0,0);struct.pack_into("<5I",b,24,0xABCDEF01,2048,3,3,0);b.extend(b"old"+bytes(2045));src.write_bytes(b)
    edited=root/"custom.dat";edited.write_bytes(b"changed")
    thread=threading.Thread(target=http.serve_forever,daemon=True);thread.start()
    with sync_playwright() as p:
        browser=p.chromium.launch(executable_path=os.environ.get("CHAO_BROWSER") or None)
        page=browser.new_page(viewport={"width":1280,"height":900})
        errors=[];page.on("pageerror", lambda exception:errors.append(str(exception)))
        page.goto(f"http://127.0.0.1:{http.server_port}/")
        expect(page.locator("h1").first).to_have_text("Start your mod")
        page.locator("#name").fill("Wizard Sample")
        expect(page.locator("#id")).to_have_value("wizard-sample")
        page.locator("#game").fill(str(game))
        page.locator("#workspace").fill(str(work))
        page.locator('#next1').click()
        page.locator('[data-target="stock"]').click()
        page.locator("#picker-entries").get_by_text("Resource",exact=True).click()
        page.locator("#picker-entries").get_by_text("original.dat",exact=True).click()
        page.locator("#edited").fill(str(edited))
        page.locator("#add-change").click()
        expect(page.locator("#queue-count")).to_have_text("1")
        page.locator('[data-kind="replace"]').click()
        page.locator("#stock").fill(str(src))
        page.locator("#list-members").click()
        page.locator("#members").get_by_text("ABCDEF01",exact=True).click()
        expect(page.locator("#key")).to_have_value("ABCDEF01")
        page.locator("#extract").click()
        expect(page.locator("#status")).to_contain_text("Extracted to")
        page.locator("#edited").fill(str(edited))
        page.locator("#add-change").click()
        expect(page.locator("#queue-count")).to_have_text("2")
        page.locator("#next2").click()
        page.locator("#build").click()
        expect(page.locator("#result")).to_be_visible(timeout=15000)
        assert (work/"wizard-sample-1.0.0/mod/wizard-sample/mod.ini").exists()
        assert src.read_bytes()==bytes(b)
        assert not errors,errors
        mobile=browser.new_page(viewport={"width":390,"height":844})
        mobile.goto(f"http://127.0.0.1:{http.server_port}/")
        assert mobile.evaluate("document.documentElement.scrollWidth")<=390
        browser.close()
    http.shutdown()
print("Browser E2E: picker, whole file + XPAC, extraction, build, responsive layout passed.")
