package com.lupbyte.ledbridge;

import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.security.*;
import java.security.cert.Certificate;
import java.security.spec.ECGenParameterSpec;
import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;
import javax.net.ssl.*;
import javax.security.auth.x500.X500Principal;

final class Crypto {
    private static final String ALIAS = "LedBridge-tls";
    private static final SecureRandom RANDOM = new SecureRandom();

    private Crypto() {}

    static String hex(byte[] bytes) {
        StringBuilder s = new StringBuilder(bytes.length * 2);
        for (byte b : bytes)
            s.append(Character.forDigit((b >> 4) & 15, 16)).append(Character.forDigit(b & 15, 16));
        return s.toString();
    }
    static byte[] unhex(String text) {
        byte[] out = new byte[text.length() / 2];
        for (int i = 0; i < out.length; i++)
            out[i] = (byte)Integer.parseInt(text.substring(i * 2, i * 2 + 2), 16);
        return out;
    }
    static String randomHex(int bytes) {
        byte[] b = new byte[bytes];
        RANDOM.nextBytes(b);
        return hex(b);
    }
    static byte[] sha256(byte[] data) throws GeneralSecurityException {
        return MessageDigest.getInstance("SHA-256").digest(data);
    }

    /** Only this hash is stored on the phone; it is also the key for {@link #proof}. */
    static String tokenHash(String token) throws GeneralSecurityException {
        return hex(sha256(token.getBytes(StandardCharsets.US_ASCII)));
    }

    /** Shows a paired client that this phone knows its token, bound to our TLS certificate. */
    static String proof(String tokenHash, String client, String nonce, String certificate)
        throws GeneralSecurityException {
        Mac mac = Mac.getInstance("HmacSHA256");
        mac.init(new SecretKeySpec(unhex(tokenHash), "HmacSHA256"));
        String text = "LedBridge hello\n" + client + "\n" + nonce + "\n" + certificate;
        return hex(mac.doFinal(text.getBytes(StandardCharsets.US_ASCII)));
    }

    /** The phone's own certificate; its private key never leaves the Android Keystore. */
    static Certificate certificate() throws Exception {
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        if (!store.containsAlias(ALIAS)) {
            KeyPairGenerator generator =
                KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, "AndroidKeyStore");
            // TLS hashes the handshake itself, so it needs DIGEST_NONE as well.
            generator.initialize(
                new KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_SIGN)
                    .setAlgorithmParameterSpec(new ECGenParameterSpec("secp256r1"))
                    .setDigests(KeyProperties.DIGEST_NONE, KeyProperties.DIGEST_SHA256,
                                KeyProperties.DIGEST_SHA384, KeyProperties.DIGEST_SHA512)
                    .setCertificateSubject(new X500Principal("CN=LED Bridge"))
                    .setCertificateSerialNumber(new BigInteger(63, RANDOM).add(BigInteger.ONE))
                    .build());
            generator.generateKeyPair();
        }
        return store.getCertificate(ALIAS);
    }
    static SSLServerSocketFactory serverSockets() throws Exception {
        certificate();
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        KeyManagerFactory keys =
            KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm());
        keys.init(store, null);
        SSLContext tls = SSLContext.getInstance("TLS");
        tls.init(keys.getKeyManagers(), null, null);
        return tls.getServerSocketFactory();
    }
}
