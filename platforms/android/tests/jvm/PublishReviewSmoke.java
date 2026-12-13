// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import java.io.IOException;
import java.util.UUID;

public final class PublishReviewSmoke {
    private interface Action {void run() throws IOException;}
    private static void check(boolean ok){if(!ok)throw new AssertionError("review invariant");}
    private static void rejects(Action action)throws IOException{
        try{action.run();throw new AssertionError("invalid approval accepted");}
        catch(IOException expected){check("sync_selection".equals(expected.getMessage()));}
    }
    public static void main(String[] args)throws IOException{
        UUID id=new UUID(1,2),ticket=new UUID(3,4);
        PublishReview choice=new PublishReview();
        rejects(choice::seal);
        rejects(()->choice.ready(ticket,1));
        check(!choice.select(id,1,false,true));
        check(!choice.select(id,0,true,true));
        check(!choice.select(new UUID(0,0),1,true,true));
        for(int i=1;i<=16;i++)check(choice.select(new UUID(1,i),i,true,true));
        check(!choice.select(new UUID(1,17),17,true,true));
        for(int i=3;i<=16;i++)check(choice.select(new UUID(1,i),i,true,false));
        check(!choice.select(id,3,true,true));
        check(choice.select(new UUID(1,1),1,true,false));
        check(choice.seal().equals("[[\""+id+"\",2]]"));
        check(!choice.select(id,2,true,false));
        rejects(choice::seal);
        rejects(()->choice.ready(null,1));
        choice.ready(ticket,100);
        rejects(()->choice.ready(ticket,101));
        check(choice.consume(true,120099).equals(ticket.toString()));
        rejects(()->choice.consume(true,120099));
        for(int mode=0;mode<5;mode++){
            PublishReview review=new PublishReview();
            check(review.select(id,1,true,true));review.seal();
            if(mode!=4)review.ready(ticket,100);
            if(mode==1)review.cancel();
            final int reason=mode;
            rejects(()->review.consume(reason!=0,reason==2?120100:reason==3?99:101));
            rejects(()->review.consume(true,102));
        }
        System.out.println("PASS manual review selection, snapshot, expiry, cancellation and one-shot consumption");
    }
}
