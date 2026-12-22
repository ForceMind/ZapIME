// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

/** Registration input checks. Availability is determined only by the selected server. */
final class AccountFormRules {
    private static final String ATOM = "[A-Za-z0-9!#$%&'*+\\-/=?^_`{|}~]+";
    private static final String DOT_ATOM = ATOM + "(?:\\." + ATOM + ")*";

    static boolean username(String name) {
        return name.matches("[A-Za-z0-9][A-Za-z0-9._-]{2,63}");
    }

    static boolean email(String email) {
        return email.isEmpty() || (email.length() <= 254 &&
                email.matches(DOT_ATOM + "@(?:" + DOT_ATOM + "|\\[[0-9A-Fa-f:.]+\\])"));
    }

    // Count Unicode scalar values, matching Go's UTF-8 rune count.
    static int passwordLength(CharSequence password) {
        int count = 0;
        for (int i = 0; i < password.length(); i++, count++) {
            char c = password.charAt(i);
            if (c == 0 || Character.isLowSurrogate(c)) return -1;
            if (Character.isHighSurrogate(c)) {
                if (++i == password.length() || !Character.isLowSurrogate(password.charAt(i))) return -1;
            }
        }
        return count;
    }

    static boolean password(CharSequence password, boolean registration) {
        int length = passwordLength(password);
        return length >= (registration ? 12 : 1) && length <= 128;
    }

    private AccountFormRules() {}
}
