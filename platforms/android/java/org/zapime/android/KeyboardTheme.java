// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import android.content.res.Configuration;

/** Keyboard palettes are instance-local; Activity colors are not mutated. */
final class KeyboardTheme {
    final boolean dark;
    final int deck, toolbar, key, special, ink, muted, accent, stroke, ripple;
    private KeyboardTheme(boolean dark) {
        this.dark=dark;
        deck=dark?0xff1b1d22:0xffe9edf4;
        toolbar=dark?0xff24262c:0xfff8faff;
        key=dark?0xff4d4d50:0xffffffff;
        special=dark?0xff31353e:0xffd4ddea;
        ink=dark?0xfff5f7fc:0xff1a2940;
        muted=dark?0xffb9b9c1:0xff626e7e;
        accent=dark?0xff99bfff:0xff155ee8;
        stroke=dark?0x20ffffff:0x14203961;
        ripple=dark?0x38ffffff:0x202b4267;
    }
    static KeyboardTheme load(Context c) {
        String mode=c.getSharedPreferences("keyboard",Context.MODE_PRIVATE).getString("theme","system");
        boolean night=(c.getResources().getConfiguration().uiMode&Configuration.UI_MODE_NIGHT_MASK)==Configuration.UI_MODE_NIGHT_YES;
        return new KeyboardTheme(mode.equals("dark") || (mode.equals("system")&&night));
    }
}
