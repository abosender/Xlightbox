package com.xlightbox.control;

import org.json.JSONObject;

import java.io.IOException;

/** Non-200 response from the Xlightbox API. Carries the parsed JSON error body. */
public class XlightboxHttpException extends IOException {
    public final int status;
    public final JSONObject body;

    public XlightboxHttpException(int status, JSONObject body) {
        super("Xlightbox HTTP " + status + ": " + messageOf(body));
        this.status = status;
        this.body = body;
    }

    private static String messageOf(JSONObject body) {
        if (body == null) return "";
        JSONObject error = body.optJSONObject("error");
        return error == null ? body.toString() : error.optString("message", "");
    }
}
