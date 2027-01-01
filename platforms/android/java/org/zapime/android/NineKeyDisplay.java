// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import org.json.JSONObject;

/** Keep raw T9 constraints in the decoder. The editor, restart checks and rail share this view. */
final class NineKeyDisplay {
    private static final String[] GROUPS={"abc","def","ghi","jkl","mno","pqrs","tuv","wxyz"};

    static String composition(JSONObject state){
        String raw=state.optString("preedit","");
        if(raw.isEmpty()||!"nine_key".equals(state.optString("layout")))return raw;
        return display(raw,state.optString("reading",""));
    }

    static String display(String raw,String reading){
        // The decoder can leave an ambiguous suffix (or no reading for a non-pinyin row).
        // Show its actual letter groups without inventing a syllable or dropping a keystroke.
        String source=reading.isEmpty()?raw:reading;
        StringBuilder out=new StringBuilder();
        for(int i=0;i<source.length();i++){
            char c=source.charAt(i);
            if(c>='2'&&c<='9')out.append('〔').append(GROUPS[c-'2']).append('〕');
            else out.append(c);
        }
        return out.toString();
    }
}
