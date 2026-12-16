package com.scpglobal.overlay.data;

import java.io.BufferedReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

public final class HttpTransport {
    private static final int CONNECT_TIMEOUT_MS = 6000;
    private static final int READ_TIMEOUT_MS = 7000;

    public static final class Response {
        public final int code;
        public final String body;
        public final String error;

        public Response(int code, String body, String error) {
            this.code = code;
            this.body = body != null ? body : "";
            this.error = error != null ? error : "";
        }

        public boolean isOk() {
            return code >= 200 && code < 300;
        }
    }

    private HttpTransport() {}

    public static Response request(String urlStr, String method, String body, String contentType) {
        HttpURLConnection conn = null;
        try {
            URL url = new URL(urlStr);
            conn = (HttpURLConnection) url.openConnection();
            conn.setConnectTimeout(CONNECT_TIMEOUT_MS);
            conn.setReadTimeout(READ_TIMEOUT_MS);
            conn.setRequestMethod(method);
            conn.setRequestProperty("Accept", "application/json");
            conn.setRequestProperty("User-Agent", "SCPGlobalAndroid/5.5");
            conn.setUseCaches(false);

            if (body != null && ("POST".equals(method) || "PUT".equals(method))) {
                byte[] bytes = body.getBytes(StandardCharsets.UTF_8);
                conn.setDoOutput(true);
                conn.setRequestProperty("Content-Type", contentType != null ? contentType : "application/json; charset=UTF-8");
                conn.setFixedLengthStreamingMode(bytes.length);
                OutputStream os = conn.getOutputStream();
                try {
                    os.write(bytes);
                    os.flush();
                } finally {
                    os.close();
                }
            }

            int code = conn.getResponseCode();
            InputStream is = (code >= 200 && code < 400) ? conn.getInputStream() : conn.getErrorStream();
            StringBuilder sb = new StringBuilder();
            if (is != null) {
                BufferedReader br = new BufferedReader(new InputStreamReader(is, StandardCharsets.UTF_8));
                try {
                    String line;
                    while ((line = br.readLine()) != null) {
                        sb.append(line);
                    }
                } finally {
                    br.close();
                }
            }
            return new Response(code, sb.toString(), "");
        } catch (Exception e) {
            String msg = e.getMessage() != null ? e.getMessage() : e.getClass().getSimpleName();
            return new Response(0, "", msg);
        } finally {
            if (conn != null) {
                conn.disconnect();
            }
        }
    }

    public static Response json(String urlStr, String method, String jsonBody) {
        return request(urlStr, method, jsonBody, "application/json; charset=UTF-8");
    }
}
