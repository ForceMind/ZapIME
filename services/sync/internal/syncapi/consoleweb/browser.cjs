// SPDX-License-Identifier: GPL-3.0-only
"use strict";
const { chromium } = require("playwright-core");
const { origin, start, pin, pw, newAdminPassword, laterAdminPassword } = JSON.parse(require("node:fs").readFileSync(0,"utf8"));
let phase = "launch";
async function main() {
  if (process.env.GITHUB_ACTIONS !== "true" || !/^https:\/\/127\.0\.0\.1:\d+$/.test(origin)) throw Error();
  const browser = await chromium.launch({channel: "chrome", args: ["--ignore-certificate-errors-spki-list="+pin]});
  try {
    const login = async (page, name, password = pw) => {
      await page.fill("#local-login",name);
      await page.fill("#local-password",password);
      await page.click('form button[type="submit"]');
    };
    const credentials = async (page, username, current, replacement) => {
      await page.fill("#admin-username", username);
      await page.fill("#admin-current-password", current);
      await page.fill("#admin-new-password", replacement);
      await page.fill("#admin-repeat-password", replacement);
      await page.getByRole("button", {name:"保存并重新登录", exact:true}).click();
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
    phase = "initial administrator";
    await login(admin, "fixtureadmin");
    await admin.getByText("首次登录", {exact:true}).waitFor();
    if (!await admin.getByRole("button",{name:"用户管理", exact:true}).isDisabled() || !await admin.getByRole("button",{name:"存储设置", exact:true}).isDisabled()) throw Error();
    await credentials(admin, "fixturemember", pw, newAdminPassword);
    await admin.locator("main .notice.error").filter({hasText:"此用户名已被使用，请换一个用户名。"}).waitFor();
    if (await admin.locator("#admin-current-password").inputValue() !== "") throw Error();
    await credentials(admin, "fixtureadminnew", pw, newAdminPassword);
    await admin.locator("#local-login").waitFor();
    if (await admin.locator("#local-login").inputValue() !== "fixtureadminnew") throw Error();
    await login(admin, "fixtureadminnew", pw);
    await admin.locator("main .notice.error").filter({hasText:"账号或密码不正确，或验证已失效，请重新核对。"}).waitFor();
    await login(admin, "fixtureadminnew", newAdminPassword);
    await admin.locator(".user-title").filter({hasText:"fixturemember"}).first().waitFor();
    phase = "daily administrator rename";
    await admin.getByRole("button",{name:"管理员账号",exact:true}).click();
    await credentials(admin, "fixtureadminlater", newAdminPassword, "");
    await admin.locator("#local-login").waitFor();
    await login(admin, "fixtureadminlater", newAdminPassword);
    await admin.locator(".user-title").filter({hasText:"fixturemember"}).first().waitFor();
    phase = "daily administrator password";
    await admin.getByRole("button",{name:"管理员账号",exact:true}).click();
    await credentials(admin, "fixtureadminlater", newAdminPassword, laterAdminPassword);
    await admin.locator("#local-login").waitFor();
    await login(admin, "fixtureadminlater", laterAdminPassword);
    await admin.locator(".user-title").filter({hasText:"fixturemember"}).first().waitFor();
    phase = "native";
    const native = await browser.newPage();
    await native.goto(start);
    await login(native,"fixturemember");
    await native.getByText("Verified",{exact:true}).waitFor();
    console.log("PASS browser registration, initial administrator credentials, daily rename and password change, admin directory and Windows loopback");
  } finally { await browser.close(); }
}
main().catch(()=>{console.log("FAIL browser stage",phase);process.exitCode=1;});
