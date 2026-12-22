// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

final class AccountFormRulesSmoke {
    private static void require(boolean result) {
        if (!result) throw new AssertionError("account form validation");
    }

    public static void main(String[] args) {
        require(AccountFormRules.username("lin_2026"));
        require(!AccountFormRules.username("ab"));
        require(!AccountFormRules.username("_abc"));
        require(!AccountFormRules.username("abc "));
        require(!AccountFormRules.username("中文abc"));
        for (int n: new int[]{11,12,128,129}) {
            StringBuilder password = new StringBuilder();
            for (int i=0;i<n;i++)password.appendCodePoint(0x1f600);
            require(AccountFormRules.passwordLength(password)==n);
            require(AccountFormRules.password(password,true)==(n>=12&&n<=128));
        }
        require(!AccountFormRules.password("12345678",true));
        require(AccountFormRules.password("12345678",false));
        require(!AccountFormRules.password("0123456789ab" + (char)0,true));
        require(!AccountFormRules.password("0123456789ab" + (char)0xd800,true));
        require(AccountFormRules.email(""));
        require(AccountFormRules.email("user+demo@example.test"));
        require(!AccountFormRules.email("bad"));
        require(!AccountFormRules.email("a..b@example.test"));
        require(!AccountFormRules.email("demo @example.test"));
        System.out.println("PASS registration form rules, Unicode count and separate login validation");
    }
}
