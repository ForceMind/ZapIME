// SPDX-License-Identifier: GPL-3.0-only
"use strict";
const { chromium } = require("playwright-core");
const { origin, start, pin, pw } = JSON.parse(require("node:fs").readFileSync(0,"utf8"));
let phase = "launch";
async function main() {
  if (process.env.GITHUB_ACTIONS !== "true" || !/^https:\/\/127\.0\.0\.1:\d+$/.test(origin)) throw Error();
  const browser = await chromium.launch({channel: "chrome", args: ["--ignore-certificate-errors-spki-list="+pin]});
  try {
    const login = async (page, name) => {
      await page.fill("#local-login",name);
      await page.fill("#local-password",pw);
      await page.click('form button[type="submit"]');
    };
    phase = "registration";
    const member = await browser.newPage();
    await member.goto(origin+"/console/");
    await member.getByText("立即注册",{exact:true}).click();
    await login(member, "fixturemember");
    await member.getByRole("button",{name:"账号安全"}).click();
    phase = "administrator";
    const admin = await browser.newPage();
    await admin.goto(origin+"/console/admin/");
    await login(admin, "fixtureadmin");
    await admin.locator(".user-title").filter({hasText:"fixturemember"}).first().waitFor();
    phase = "native";
    const native = await browser.newPage();
    await native.goto(start);
    await login(native,"fixturemember");
    await native.getByText("Verified",{exact:true}).waitFor();
    console.log("PASS browser registration, admin directory and Windows loopback");
  } finally { await browser.close(); }
}
main().catch(()=>{console.log("FAIL browser stage",phase);process.exitCode=1;});
