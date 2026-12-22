// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import android.util.JsonReader;
import android.util.JsonToken;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.net.URI;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;
import org.json.JSONException;
import org.json.JSONObject;

/** Native HTTPS account requests directed to the user-confirmed origin. */
final class NativeAccount {
    static AccountLoginProtocol.Config active(Context context) {
        String origin = AccountWorkspace.activeOrigin(context);
        if (origin != null) {
            try { return AccountLoginProtocol.Config.nativeConfig(origin); }
            catch (SyncHttp.Failure invalid) { throw new IllegalStateException("invalid_account_workspace"); }
        }
        return AccountLoginDeployment.config();
    }
    static final class Capability {
        final AccountLoginProtocol.Config config;
        final boolean registration, mail, external;

        Capability(AccountLoginProtocol.Config config, boolean registration, boolean mail, boolean external) {
            this.config = config;
            this.registration = registration;
            this.mail = mail;
            this.external = external;
        }
    }

    static final class Proof {
        final SyncEnrollmentVault.Scope scope;
        final String token;

        Proof(SyncEnrollmentVault.Scope scope, String token) {
            this.scope = scope;
            this.token = token;
        }
    }

    static Capability detect(String address, SyncHttp.Cancellation cancel) throws IOException {
        AccountLoginProtocol.Config config = AccountLoginProtocol.Config.nativeConfig(address);
        byte[] reply = SyncHttp.nativeAccount(config.syncServer, "native-config", null, cancel);
        try {
            return parseCapability(config, reply);
        } finally {
            Arrays.fill(reply, (byte) 0);
        }
    }

    static Capability parseCapability(AccountLoginProtocol.Config config, byte[] reply) throws IOException {
        Set<String> seen = new HashSet<>();
        boolean registration = false, mail = false, external = false;
        try (JsonReader reader = reader(reply)) {
            reader.beginObject();
            while (reader.hasNext()) {
                String field = reader.nextName();
                if (!seen.add(field)) throw new IOException();
                switch (field) {
                    case "protocol":
                        if (reader.peek() != JsonToken.NUMBER || !"1".equals(reader.nextString())) throw new IOException();
                        break;
                    case "origin":
                        if (reader.peek() != JsonToken.STRING || !config.syncServer.toString().equals(reader.nextString()))
                            throw new IOException();
                        break;
                    case "registration_open": registration = bool(reader); break;
                    case "mail_enabled": mail = bool(reader); break;
                    case "oidc_enabled": external = bool(reader); break;
                    default: throw new IOException();
                }
            }
            reader.endObject();
            if (reader.peek() != JsonToken.END_DOCUMENT || seen.size() != 5) throw new IOException();
            return new Capability(config, registration, mail, external);
        } catch (IOException | RuntimeException invalid) {
            throw new SyncHttp.Failure("response");
        }
    }

    static Proof login(Capability capability, String username, char[] password, SyncHttp.Cancellation cancel)
            throws IOException {
        byte[] request = json("login", username, "password", new String(password));
        String token;
        try {
            token = token(capability.config.syncServer, request, cancel);
        } finally {
            Arrays.fill(request, (byte) 0);
            Arrays.fill(password, '\0');
        }
        byte[] identity = SyncHttp.accountLogin(capability.config, token, cancel);
        try {
            return new Proof(AccountLoginExchange.parseIdentity(capability.config, identity), token);
        } finally {
            Arrays.fill(identity, (byte) 0);
        }
    }

    private static String token(URI server, byte[] body, SyncHttp.Cancellation cancel) throws IOException {
        byte[] reply = SyncHttp.nativeAccount(server, "native-login", body, cancel);
        try {
            return parseToken(reply);
        } finally {
            Arrays.fill(reply, (byte) 0);
        }
    }

    static String parseToken(byte[] reply) throws IOException {
        Set<String> seen = new HashSet<>();
        String token = null;
        try (JsonReader reader = reader(reply)) {
            reader.beginObject();
            while (reader.hasNext()) {
                String field = reader.nextName();
                if (!seen.add(field)) throw new IOException();
                switch (field) {
                    case "access_token":
                        if (reader.peek() != JsonToken.STRING) throw new IOException();
                        token = reader.nextString();
                        break;
                    case "token_type":
                        if (reader.peek() != JsonToken.STRING || !"Bearer".equals(reader.nextString())) throw new IOException();
                        break;
                    case "expires_in":
                        if (reader.peek() != JsonToken.NUMBER || !"240".equals(reader.nextString())) throw new IOException();
                        break;
                    case "scope":
                        if (reader.peek() != JsonToken.STRING || !AccountLoginProtocol.SCOPE.equals(reader.nextString()))
                            throw new IOException();
                        break;
                    default: throw new IOException();
                }
            }
            reader.endObject();
            if (reader.peek() != JsonToken.END_DOCUMENT || seen.size() != 4) throw new IOException();
            SyncHttp.validateAccessToken(token);
            return token;
        } catch (IOException | RuntimeException invalid) {
            throw new SyncHttp.Failure("login_response");
        }
    }

    static void register(Capability capability, String username, char[] password, String email,
            SyncHttp.Cancellation cancel) throws IOException {
        try {
            if (!capability.registration) throw new SyncHttp.Failure("forbidden");
            action(capability, "native-register", json("username", username,
                    "password", new String(password), "email", email), cancel);
        } finally {
            Arrays.fill(password, '\0');
        }
    }

    static void forgot(Capability capability, String username, SyncHttp.Cancellation cancel) throws IOException {
        if (!capability.mail) throw new SyncHttp.Failure("forbidden");
        action(capability, "forgot", json("login", username), cancel);
    }

    private static void action(Capability capability, String name, byte[] body, SyncHttp.Cancellation cancel)
            throws IOException {
        byte[] reply = null;
        try {
            reply = SyncHttp.nativeAccount(capability.config.syncServer, name, body, cancel);
            try (JsonReader reader = reader(reply)) {
                reader.beginObject();
                if (!reader.hasNext() || !"ok".equals(reader.nextName()) || !bool(reader) || reader.hasNext())
                    throw new IOException();
                reader.endObject();
                if (reader.peek() != JsonToken.END_DOCUMENT) throw new IOException();
            } catch (IOException | RuntimeException invalid) {
                throw new SyncHttp.Failure("response");
            }
        } finally {
            Arrays.fill(body, (byte) 0);
            if (reply != null) Arrays.fill(reply, (byte) 0);
        }
    }

    private static boolean bool(JsonReader reader) throws IOException {
        if (reader.peek() != JsonToken.BOOLEAN) throw new IOException();
        return reader.nextBoolean();
    }

    private static JsonReader reader(byte[] wire) {
        JsonReader reader = new JsonReader(new InputStreamReader(new ByteArrayInputStream(wire),
                StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                        .onUnmappableCharacter(CodingErrorAction.REPORT)));
        reader.setLenient(false);
        return reader;
    }

    private static byte[] json(String... fields) throws IOException {
        JSONObject value = new JSONObject();
        try {
            for (int n = 0; n < fields.length; n += 2) value.put(fields[n], fields[n + 1]);
            return value.toString().getBytes(StandardCharsets.UTF_8);
        } catch (JSONException invalid) {
            throw new IOException("native_account_request");
        }
    }

    private NativeAccount() {}
}
