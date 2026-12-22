// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import javax.net.ssl.*;

/** Explicit identity/public-key descriptor requests only. Platform TLS and hostname verification stay unchanged. */
final class SyncHttp {
    static final int MAX_PUSH_BYTES=100000,MAX_ACK_BYTES=100000,MAX_PULL_BYTES=10*1024*1024;
    static final class Failure extends IOException {
        final String code;
        Failure(String code){super("sync_"+code);this.code=code;}
    }
    static final class Cancellation {
        private final AtomicBoolean cancelled=new AtomicBoolean();
        void cancel(){cancelled.set(true);}
        void check()throws Failure{if(cancelled.get()||Thread.currentThread().isInterrupted())throw new Failure("cancelled");}
    }
    static URI origin(String value)throws Failure {
        try{
            if(value==null||value.length()>2048||!value.equals(value.trim()))throw new IllegalArgumentException();
            URI uri=new URI(value);String path=uri.getRawPath();
            if(!"https".equalsIgnoreCase(uri.getScheme())||uri.getHost()==null||uri.getRawUserInfo()!=null
                    ||uri.getRawQuery()!=null||uri.getRawFragment()!=null||uri.getRawAuthority().contains("%")
                    ||!(path==null||path.isEmpty()||path.equals("/"))||uri.getPort()==0||uri.getPort()>65535||uri.getPort()< -1)throw new IllegalArgumentException();
            return new URI("https",null,uri.getHost().toLowerCase(Locale.ROOT),uri.getPort()==443?-1:uri.getPort(),null,null,null);
        }catch(URISyntaxException|IllegalArgumentException invalid){throw new Failure("server");}
    }
    static void token(char[] value)throws Failure {
        if(value==null||value.length!=48)throw new Failure("credential");
        String text=new String(value);byte[] decoded=null;
        try{
            if(!text.startsWith("zap1_"))throw new IllegalArgumentException();
            String raw=text.substring(5);decoded=Base64.getUrlDecoder().decode(raw);
            if(decoded.length!=32||!Base64.getUrlEncoder().withoutPadding().encodeToString(decoded).equals(raw))throw new IllegalArgumentException();
        }catch(IllegalArgumentException invalid){throw new Failure("credential");}
        finally{if(decoded!=null)Arrays.fill(decoded,(byte)0);}
    }
    private static int timeout(long deadline,Cancellation cancellation)throws Failure {
        cancellation.check();long remaining=TimeUnit.NANOSECONDS.toMillis(deadline-System.nanoTime());
        if(remaining<=0)throw new Failure("timeout");return (int)Math.max(1,Math.min(5000,remaining));
    }
    static byte[] session(URI server,char[] credential,Cancellation cancellation)throws Failure {
        return request(server,credential,cancellation,"/v1/session","GET",null,4096,null,false);
    }
    /** Only the normalized public descriptor encoding is permitted in a PUT body. */
    static byte[] keyDescriptor(URI server,char[] credential,byte[] registration,Cancellation cancellation)throws Failure {
        return keyDescriptor(server,credential,registration,false,cancellation);
    }
    static byte[] keyDescriptor(URI server,char[] credential,byte[] registration,boolean initialize,Cancellation cancellation)throws Failure {
        return keyDescriptor(server,credential,registration,initialize,cancellation,null);
    }
    static final class Capabilities {
        boolean consoleMaterial;
    }
    static byte[] keyDescriptor(URI server,char[] credential,byte[] registration,boolean initialize,Cancellation cancellation,Capabilities capabilities)throws Failure {
        if(initialize&&registration==null)throw new Failure("key_request");
        if(registration!=null&&(registration.length==0||registration.length>1024))throw new Failure("key_request");
        byte[] body=registration==null?null:registration.clone();
        try{
            if(body!=null){
                if(body.length==0||body.length>1024)throw new Failure("key_request");
                String wire=new String(body,StandardCharsets.US_ASCII);
                java.util.regex.Matcher shape=java.util.regex.Pattern.compile("\\{\"version\":1,\"key_id\":\"([0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})\",\"material_sha256\":\"[0-9a-f]{64}\"\\}").matcher(wire);
                if(!shape.matches()||shape.group(1).equals("00000000-0000-0000-0000-000000000000"))throw new Failure("key_request");
            }
            if (body == null && capabilities != null) {
                token(credential);
                if (!server.equals(origin(server.toString()))) throw new Failure("server");
                return exchange(server.resolve("/v1/key-descriptor"),"Bearer "+new String(credential),cancellation,
                        "GET",null,"application/json","application/json",2048,"key_conflict",false,capabilities);
            }
            return request(server,credential,cancellation,initialize?"/v1/key-descriptor/initialize":"/v1/key-descriptor",
                    body==null?"GET":"PUT",body,2048,"key_conflict",false);
        }finally{if(body!=null)Arrays.fill(body,(byte)0);}
    }
    /** Caller must supply the exact durable staged ciphertext request. No JSON
     * parsing, decryption, normalization or application retry occurs here.
     */
    static byte[] push(URI server,char[] credential,byte[] frozen,Cancellation cancellation)throws Failure {
        if(frozen==null||frozen.length==0||frozen.length>MAX_PUSH_BYTES)throw new Failure("transfer_request");
        byte[] body=frozen.clone();
        try{return request(server,credential,cancellation,"/v1/changes","POST",body,MAX_ACK_BYTES,"revision_conflict",true);}
        finally{Arrays.fill(body,(byte)0);}
    }
    static byte[] pull(URI server,char[] credential,long after,int limit,Cancellation cancellation)throws Failure {
        if(after<0||limit<1||limit>100)throw new Failure("transfer_request");
        return request(server,credential,cancellation,"/v1/changes?after="+after+"&limit="+limit,"GET",null,MAX_PULL_BYTES,"revision_conflict",true);
    }
    static byte[] scopedPull(URI server,char[] credential,int kind,long after,int limit,Cancellation cancellation)throws Failure {
        if((kind!=1&&kind!=3&&kind!=4&&kind!=5)||after<0||limit<1||limit>100)throw new Failure("transfer_request");
        return request(server,credential,cancellation,"/v1/changes/scoped?kind="+kind+"&after="+after+"&limit="+limit,
                "GET",null,MAX_PULL_BYTES,"revision_conflict",true);
    }
    static byte[] devices(URI server,char[] credential,Cancellation cancel)throws Failure {
        return request(server,credential,cancel,"/v1/devices","GET",null,512*1024,null,false);
    }
    static byte[] revoke(URI server,char[] credential,String accessToken,java.util.UUID target,Cancellation cancel)throws Failure {
        if(server==null||!server.equals(origin(server.toString()))||target==null)throw new Failure("server");
        token(credential);validateAccessToken(accessToken);
        byte[] body=("{\"device_id\":\""+target+"\"}").getBytes(StandardCharsets.UTF_8);
        try{return exchange(server.resolve("/v1/account/devices/revoke"),"Bearer "+accessToken,cancel,
                "POST",body,"application/json","application/json",4096,null,false,null,new String(credential));}
        finally{Arrays.fill(body,(byte)0);}
    }
    private static byte[] request(URI server,char[] credential,Cancellation cancellation,String path,String method,byte[] body,int maximum,String conflict,boolean transfer)throws Failure {
        if(server==null||!server.equals(origin(server.toString()))||cancellation==null)throw new Failure("server");
        token(credential);
        return jsonRequest(server.resolve(path),"Bearer "+new String(credential),cancellation,method,body,
                "application/json",maximum,conflict,transfer);
    }
    static byte[] exchangeLogin(AccountLoginProtocol.Exchange exchange,Cancellation cancellation)throws Failure {
        if(exchange==null||cancellation==null)throw new Failure("login_config");
        byte[] body=exchange.body();
        try{return jsonRequest(exchange.config.token,null,cancellation,"POST",body,
                "application/x-www-form-urlencoded",32768,null,false);}
        finally{Arrays.fill(body,(byte)0);}
    }
    static byte[] accountLogin(AccountLoginProtocol.Config config,String accessToken,Cancellation cancellation)throws Failure {
        if(config==null||cancellation==null)throw new Failure("login_config");
        validateAccessToken(accessToken);
        return exchange(config.syncServer.resolve("/v1/account-login"),"Bearer "+accessToken,
                cancellation,"GET",null,"application/json","application/json",1024,null,false,null,null,config.builtin());
    }
    static byte[] nativeAccount(URI server,String operation,byte[] body,Cancellation cancellation)throws Failure {
        if(server==null||!server.equals(origin(server.toString()))||cancellation==null)
            throw new Failure("server");
        boolean detect="native-config".equals(operation);
        if(!detect&&!"native-login".equals(operation)&&!"native-register".equals(operation)&&!"forgot".equals(operation))
            throw new Failure("login_config");
        if(detect ? body!=null : body==null||body.length==0||body.length>8192)
            throw new Failure("login_config");
        return exchange(server.resolve("/console/api/local/"+operation),null,cancellation,
                detect?"GET":"POST",body,"application/json","application/json",detect?4096:32768,
                "native-register".equals(operation)?"account_taken":null,false,null,null,false,detect?null:server.toString());
    }
    static void validateAccessToken(String accessToken)throws Failure {
        if(accessToken==null||accessToken.length()>16384
                ||!accessToken.matches("[A-Za-z0-9_-]+\\.[A-Za-z0-9_-]+\\.[A-Za-z0-9_-]+"))throw new Failure("login_response");
    }
    static byte[] enrollment(AccountLoginProtocol.Config config,String accessToken,byte[] body,boolean claim,
            Cancellation cancellation)throws Failure {
        if(config==null||cancellation==null)throw new Failure("login_config");
        if(body==null||body.length==0||body.length>4096)throw new Failure("enrollment_request");
        validateAccessToken(accessToken);
        String path=claim?"/v1/device-enrollment/claim":"/v1/device-enrollment";
        return jsonRequest(config.syncServer.resolve(path),"Bearer "+accessToken,cancellation,
                "POST",body,"application/json",2048,claim?"enrollment_pending":null,false);
    }
    static byte[] automaticEnrollment(AccountLoginProtocol.Config config,String accessToken,byte[] body,
            Cancellation cancellation)throws Failure {
        if(config==null||cancellation==null)throw new Failure("login_config");
        if(body==null||body.length==0||body.length>4096)throw new Failure("enrollment_request");
        validateAccessToken(accessToken);
        return jsonRequest(config.syncServer.resolve("/v1/device-enrollment/automatic"),"Bearer "+accessToken,cancellation,
                "POST",body,"application/json",2048,null,false);
    }
    private static byte[] jsonRequest(URI endpoint,String authorization,Cancellation cancellation,String method,
            byte[] body,String contentType,int maximum,String conflict,boolean transfer)throws Failure {
        return exchange(endpoint,authorization,cancellation,method,body,contentType,"application/json",maximum,conflict,transfer,null);
    }
    static byte[] consoleMaterial(URI server,char[] credential,byte[] imported,Cancellation cancel)throws Failure {
        if (server==null || !server.equals(origin(server.toString())) || imported!=null && imported.length!=72) throw new Failure("key_request");
        token(credential);
        String path = imported==null ? "/v1/console-material/enable" : "/v1/console-material/import";
        byte[] result=exchange(server.resolve(path),"Bearer "+new String(credential),cancel,"POST",
                imported==null ? new byte[0] : imported,"application/octet-stream","application/octet-stream",72,"console_material_missing",false,null);
        if (result.length!=72) {Arrays.fill(result,(byte)0); throw new Failure("key_response");}
        return result;
    }
    private static byte[] exchange(URI endpoint,String authorization,Cancellation cancellation,String method,
            byte[] body,String contentType,String responseType,int maximum,String conflict,boolean transfer,Capabilities capabilities)throws Failure {
        return exchange(endpoint,authorization,cancellation,method,body,contentType,responseType,maximum,conflict,transfer,capabilities,null);
    }
    private static byte[] exchange(URI endpoint,String authorization,Cancellation cancellation,String method,
            byte[] body,String contentType,String responseType,int maximum,String conflict,boolean transfer,
            Capabilities capabilities,String devices)throws Failure {
        return exchange(endpoint,authorization,cancellation,method,body,contentType,responseType,maximum,conflict,transfer,capabilities,devices,false);
    }
    private static byte[] exchange(URI endpoint,String authorization,Cancellation cancellation,String method,
            byte[] body,String contentType,String responseType,int maximum,String conflict,boolean transfer,
            Capabilities capabilities,String devices,boolean accountDisplay)throws Failure {
        return exchange(endpoint,authorization,cancellation,method,body,contentType,responseType,
                maximum,conflict,transfer,capabilities,devices,accountDisplay,null);
    }
    private static byte[] exchange(URI endpoint,String authorization,Cancellation cancellation,String method,
            byte[] body,String contentType,String responseType,int maximum,String conflict,boolean transfer,
            Capabilities capabilities,String devices,boolean accountDisplay,String nativeOrigin)throws Failure {
        cancellation.check();HttpsURLConnection connection=null;
        long deadline=System.nanoTime()+TimeUnit.SECONDS.toNanos(12);
        try{
            connection=(HttpsURLConnection)endpoint.toURL().openConnection();
            connection.setInstanceFollowRedirects(false);connection.setUseCaches(false);
            connection.setConnectTimeout(timeout(deadline,cancellation));connection.setReadTimeout(timeout(deadline,cancellation));
            connection.setRequestMethod(method);connection.setRequestProperty("Accept",responseType);
            if(authorization!=null)connection.setRequestProperty("Authorization",authorization);
            if(devices!=null)connection.setRequestProperty("X-ZapIME-Device",devices);
            if(accountDisplay)connection.setRequestProperty("X-ZapIME-Account-Display","1");
            if(nativeOrigin!=null)connection.setRequestProperty("Origin",nativeOrigin);
            if(body!=null){
                connection.setDoOutput(true);connection.setFixedLengthStreamingMode(body.length);connection.setRequestProperty("Content-Type",contentType);
                cancellation.check();try(OutputStream out=connection.getOutputStream()){cancellation.check();out.write(body);out.flush();}
            }
            // Refresh the read budget after connect/body output. DNS and output
            // writes are still platform I/O; cancellation is cooperative.
            connection.setReadTimeout(timeout(deadline,cancellation));
            int status=connection.getResponseCode();cancellation.check();
            if(status!=200){
                if(status>=300&&status<400)throw new Failure("redirect");
                if(conflict!=null&&status==409) {
                    if ("account_taken".equals(conflict)) throw registrationConflict(connection,cancellation,deadline);
                    throw new Failure(conflict);
                }
                if (endpoint.getPath().startsWith("/console/api/local/")) {
                    if (status==400) throw new Failure("invalid");
                    if (status>=500) throw new Failure("unavailable");
                }
                if(transfer&&status==413)throw new Failure("payload_too_large");
                if(transfer&&status==507)throw new Failure("storage_full");
                throw new Failure(status==401?"unauthorized":status==403?"forbidden":status==404?"unsupported":status==429?"limited":"http");
            }
            String type=connection.getContentType();
            if(type==null||!type.split(";",2)[0].trim().equalsIgnoreCase(responseType))throw new Failure("response");
            if(capabilities!=null)capabilities.consoleMaterial="1".equals(connection.getHeaderField("Zapime-Console-Material"));
            long length=connection.getContentLengthLong();if(length>maximum)throw new Failure("response");
            ByteArrayOutputStream out=new ByteArrayOutputStream((int)Math.max(32,Math.min(length,maximum)));byte[] buffer=new byte[8192];
            try(InputStream in=connection.getInputStream()){
                while(true){connection.setReadTimeout(timeout(deadline,cancellation));int count=in.read(buffer);if(count<0)break;
                    if(out.size()+count>maximum)throw new Failure("response");out.write(buffer,0,count);
                }
            }finally{Arrays.fill(buffer,(byte)0);}
            cancellation.check();if(out.size()==0)throw new Failure("response");return out.toByteArray();
        }catch(Failure known){throw known;}
        catch(SSLException tls){cancellation.check();throw new Failure("tls");}
        catch(SocketTimeoutException timeout){cancellation.check();throw new Failure("timeout");}
        catch(IOException|RuntimeException unavailable){cancellation.check();throw new Failure("network");}
        finally{if(connection!=null)connection.disconnect();}
    }
    // Only native registration has these two defined 409 codes. Validate a
    // bounded fixed response without displaying or retaining server prose.
    private static Failure registrationConflict(HttpsURLConnection connection,Cancellation cancellation,long deadline)
            throws Failure {
        String type=connection.getContentType();
        if(type==null||!type.split(";",2)[0].trim().equalsIgnoreCase("application/json"))
            return new Failure("account_taken");
        byte[] bytes=new byte[96];
        try(InputStream input=connection.getErrorStream()){
            if(input==null)return new Failure("account_taken");
            int used=0;
            while(used<bytes.length){
                connection.setReadTimeout(timeout(deadline,cancellation));
                int read=input.read(bytes,used,bytes.length-used);
                if(read<0)break;
                if(read==0)return new Failure("account_taken");
                used+=read;
            }
            cancellation.check();
            if(used==bytes.length)return new Failure("account_taken");
            if(matchesAscii(bytes,used,"{\"error\":\"username_taken\"}\n"))return new Failure("username_taken");
            if(matchesAscii(bytes,used,"{\"error\":\"email_already_verified\"}\n"))return new Failure("email_taken");
            return new Failure("account_taken");
        }catch(Failure known){throw known;}
        catch(IOException failure){cancellation.check();return new Failure("account_taken");}
        finally{Arrays.fill(bytes,(byte)0);}
    }
    private static boolean matchesAscii(byte[] bytes,int used,String expected){
        if(used!=expected.length())return false;
        for(int i=0;i<used;i++)if(bytes[i]!=expected.charAt(i))return false;
        return true;
    }
    private SyncHttp(){}
}
