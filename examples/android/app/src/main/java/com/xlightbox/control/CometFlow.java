package com.xlightbox.control;

import android.graphics.Color;

import java.util.Random;

/**
 * Geometry and color math for the app-driven "flow" effect (comet).
 *
 * The ESP32 firmware v2.0.0 only knows static/breathe, so the comet is rendered
 * here: every frame the app sends a full pixel frame with save="none".
 *
 * A head position moves forward around the LED ring. The {@code tail} parameter
 * is how many LEDs the comet lights: the head stays at full brightness and the
 * trail fades with a perceptual gamma behind it, so the head is always the
 * dominant LED and the tail darkens evenly over its length.
 */
final class CometFlow {
    private CometFlow() {
    }

    /** Returns the per-LED colors for a given fractional head position (0..count). */
    static int[] frame(int[] baseColors, float head, int tail, float gamma) {
        int[] out = new int[baseColors.length];
        frameInto(baseColors, head, tail, gamma, out);
        return out;
    }

    /** Allocation-free variant used by the 60fps render loop. */
    static void frameInto(int[] baseColors, float head, int tail, float gamma, int[] out) {
        int count = baseColors.length;
        int tailLen = Math.max(1, Math.min(tail, count));
        for (int i = 0; i < count; i++) {
            float distance = (head - i) % count;
            if (distance < 0) {
                distance += count;
            }
            float factor = 1f - distance / tailLen;
            if (factor <= 0f) {
                out[i] = 0;
            } else {
                out[i] = scale(baseColors[i], (float) Math.pow(factor, gamma));
            }
        }
    }

    /** Multiplies a color's RGB channels by a 0..1 factor. */
    static int scale(int color, float factor) {
        int r = Math.round(Color.red(color) * factor);
        int g = Math.round(Color.green(color) * factor);
        int b = Math.round(Color.blue(color) * factor);
        return Color.rgb(clamp(r), clamp(g), clamp(b));
    }

    /**
     * Generates a random vivid seven-hue rainbow for the 8 LEDs (the 8th repeats
     * the first hue so the ring closes cleanly).
     */
    static int[] rainbow(int count) {
        int[] out = new int[count];
        Random random = new Random();
        int offset = random.nextInt(360);
        float[] hsv = new float[]{0f, 0.9f, 1f};
        for (int i = 0; i < count; i++) {
            hsv[0] = (offset + (i % 7) * (360f / 7f)) % 360f;
            out[i] = Color.HSVToColor(hsv);
        }
        return out;
    }

    private static int clamp(int value) {
        return value < 0 ? 0 : (value > 255 ? 255 : value);
    }
}
