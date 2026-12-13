// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import java.io.IOException;
import java.util.LinkedHashMap;
import java.util.UUID;

/** A page-local, immutable-on-inspection manual choice. Never persisted. */
final class PublishReview {
    private final LinkedHashMap<UUID,Long> choices=new LinkedHashMap<>();
    private boolean sealed,spent;
    private UUID ticket;
    private long readyAt;
    int size(){return choices.size();}
    boolean select(UUID id,long revision,boolean eligible,boolean checked){
        if(sealed||spent||id==null||id.equals(new UUID(0,0))||revision<=0||!eligible)return false;
        if(!checked)return choices.remove(id)!=null;
        if(choices.size()>=16||choices.containsKey(id))return false;
        choices.put(id,revision);
        return true;
    }
    String seal()throws IOException{
        if(spent||sealed||choices.isEmpty())throw new IOException("sync_selection");
        sealed=true;
        StringBuilder out=new StringBuilder("[");
        for(UUID id:choices.keySet()){
            if(out.length()>1)out.append(',');
            out.append("[\"").append(id).append("\",").append(choices.get(id)).append(']');
        }
        return out.append(']').toString();
    }
    void ready(UUID proof,long now)throws IOException{
        if(!sealed||spent||ticket!=null||proof==null||proof.equals(new UUID(0,0)))throw new IOException("sync_selection");
        ticket=proof;readyAt=now;
    }
    String consume(boolean confirmed,long now)throws IOException{
        UUID value=ticket;
        cancel();
        if(!confirmed||value==null||now<readyAt||now-readyAt>=120000)throw new IOException("sync_selection");
        return value.toString();
    }
    void cancel(){spent=true;ticket=null;}
}
