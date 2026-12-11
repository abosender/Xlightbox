package com.xlightbox.control;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Arrays;

/**
 * Audio helpers for the pre-rendered story clips: WAV decoding, peak
 * normalisation and the PCM -> brightness envelope that feeds the firmware's
 * native {@code sound} effect.
 *
 * <p>The clips are bundled in {@code assets/stories/story_0..2.wav}
 * (24 kHz mono PCM16), so nothing is synthesised on the device and no model
 * files are needed. All methods are blocking; decode/envelope work belongs on
 * a background executor, never on the UI thread.
 */
public final class SpeechAudio {

    /** Story clip / AudioTrack sample rate. */
    public static final int SAMPLE_RATE = 24000;

    /** Envelope window: 40 ms, matching the firmware's default sound frameMs. */
    public static final int FRAME_MS = 40;

    /** Hard cap so the POST body stays under the firmware's 2048-byte limit. */
    public static final int MAX_LEVELS = 400;

    /** Peak the PCM is scaled to before playback (clips are quiet raw TTS renders). */
    public static final float TARGET_PEAK = 0.9f;

    // ------------------------------------------------------------- envelope

    /** Default dynamics (0..100): sigmoid steepness around the speech median. */
    public static final int DYNAMICS_DEFAULT = 18;

    /**
     * Frames quieter than this (dBFS) are ignored when estimating the speech
     * level, so pauses cannot drag the reference down.
     */
    private static final double VOICED_DB = -55.0;
    /** Below this relative level (dB vs. the speech median) the strip is dark. */
    private static final double GATE_REL_DB = -18.0;
    /** Sigmoid steepness: k = 0.10 .. 0.30 as dynamics goes 0 .. 100. */
    private static final double SIGMOID_K_MIN = 0.10;
    private static final double SIGMOID_K_SPAN = 0.20;
    /**
     * Ballistics: fast attack, short release. The release is around one
     * envelope frame, so gaps between words fall dark in 1-2 frames.
     */
    private static final double ATTACK_MS = 12.0;
    private static final double RELEASE_MS_MIN = 40.0;
    private static final double RELEASE_MS_SPAN = 40.0;

    // ---- music mapping (per-frame peak, robust range, contrast curve) ----

    /** Robust dynamic-range edges: 5th..95th percentile of frame peaks. */
    private static final double MUSIC_RANGE_LOW_PCT = 5.0;
    private static final double MUSIC_RANGE_HIGH_PCT = 95.0;
    /** Never let a flat passage expand a range narrower than this. */
    private static final double MUSIC_MIN_RANGE_DB = 6.0;
    /** gamma = 1.15 .. 1.90 as dynamics goes 0 .. 100. */
    private static final double MUSIC_GAMMA_MIN = 1.15;
    private static final double MUSIC_GAMMA_SPAN = 0.75;
    /** Music release: 30..60 ms (about one 60 ms frame; gaps fall fast). */
    private static final double MUSIC_RELEASE_MS_MIN = 30.0;
    private static final double MUSIC_RELEASE_MS_SPAN = 30.0;

    /**
     * Converts PCM into the firmware's brightness envelope.
     *
     * <p>The mapping is <b>relative to the clip's own speech level</b>, because
     * normal intonation hovers around that average and that is where detail is
     * wanted. Per 40 ms window:
     * <pre>
     *   db       = 20*log10(rms + 1e-9)
     *   speechDb = median(db of frames above -55 dBFS)      // robust reference
     *   rel      = db - speechDb
     *   k        = 0.10 + 0.20*dynamics/100
     *   target   = 100 / (1 + exp(-k*rel))                  // sigmoid
     *   gate     : rel &lt; -18 dB -> 0
     * </pre>
     * At dynamics 60 (k≈0.22) the sigmoid is ~15 levels per 3 dB around the
     * average: small intonation changes are visible, quiet speech flattens
     * toward 0 and loud peaks saturate instead of clipping hard.
     *
     * <p>A one-pole ballistic (attack 12 ms, release 40..80 ms) runs on the
     * normalized value before quantising to 0..100.
     *
     * <p>{@code frameMs} only grows (to 60/80/100 ms) when the clip is longer
     * than {@link #MAX_LEVELS} could cover at 40 ms, keeping the body small.
     *
     * @param dynamics 0 = gentle curve (k=0.10), 100 = sensitive (k=0.30)
     */
    public static Envelope buildEnvelope(float[] samples, int sampleRate, int dynamics) {
        if (samples == null || samples.length == 0 || sampleRate <= 0) {
            return new Envelope(new int[] {0}, FRAME_MS);
        }
        int dynamicsPct = Math.max(0, Math.min(100, dynamics));
        int frameMs = frameMsFor(samples.length, sampleRate);
        int windowSamples = Math.max(1, Math.round(sampleRate * frameMs / 1000f));
        int windows = (int) Math.min(MAX_LEVELS, Math.max(1, Math.ceil(samples.length / (double) windowSamples)));

        // Pass 1: per-frame dBFS + the median of the voiced frames.
        double[] db = new double[windows];
        double[] voiced = new double[windows];
        int voicedCount = 0;
        for (int w = 0; w < windows; w++) {
            int start = w * windowSamples;
            int end = Math.min(samples.length, start + windowSamples);
            double sum = 0.0;
            for (int i = start; i < end; i++) {
                float s = samples[i];
                sum += s * s;
            }
            int count = Math.max(1, end - start);
            db[w] = 20.0 * Math.log10(Math.sqrt(sum / count) + 1e-9);
            if (db[w] >= VOICED_DB) {
                voiced[voicedCount++] = db[w];
            }
        }
        if (voicedCount == 0) {
            return new Envelope(new int[windows], frameMs); // silence
        }
        Arrays.sort(voiced, 0, voicedCount);
        double speechDb = voiced[voicedCount / 2];

        double k = SIGMOID_K_MIN + SIGMOID_K_SPAN * dynamicsPct / 100.0;
        double attackAlpha = onePoleAlpha(frameMs, ATTACK_MS);
        double releaseAlpha = onePoleAlpha(frameMs,
                RELEASE_MS_MIN + RELEASE_MS_SPAN * dynamicsPct / 100.0);

        // Pass 2: relative sigmoid + ballistics.
        int[] levels = new int[windows];
        double smoothed = 0.0;
        for (int w = 0; w < windows; w++) {
            double rel = db[w] - speechDb;
            double target = rel < GATE_REL_DB ? 0.0 : 1.0 / (1.0 + Math.exp(-k * rel));
            double alpha = target > smoothed ? attackAlpha : releaseAlpha;
            smoothed += (target - smoothed) * alpha;
            levels[w] = (int) Math.round(100.0 * Math.max(0.0, Math.min(1.0, smoothed)));
        }

        // Fade the tail so the strip is dark before we hand the effect back.
        fadeTail(levels);
        return new Envelope(levels, frameMs);
    }

    /**
     * Music variant of {@link #buildEnvelope}: piano has a flat RMS but a wide
     * peak range, so this uses the per-frame <b>peak</b> and normalises the
     * clip's own robust dynamic range (5th..95th percentile of frame peaks)
     * to 0..100, then applies a contrast gamma.
     *
     * <pre>
     *   peakDb = 20*log10(max|sample| + 1e-9) per frame
     *   lo, hi = percentile(peakDb, 5%), percentile(peakDb, 95%)  (hi-lo >= 6 dB)
     *   x      = clamp((peakDb - lo) / (hi - lo), 0, 1)
     *   gamma  = 1.15 + 0.75*dynamics/100      // Dynamics = music contrast
     *   level  = 100 * pow(x, gamma)
     * </pre>
     * gamma &gt; 1 pulls the median below 50 and makes accents pop while quiet
     * notes fall toward black. Ballistics: attack 12 ms, release 30..60 ms.
     * frameMs promotion, the 400-level cap and the 3-frame dark tail are shared
     * with the speech path.
     *
     * @param dynamics 0 = gentle contrast (gamma 1.15), 100 = strong (1.90)
     */
    public static Envelope buildMusicEnvelope(float[] samples, int sampleRate, int dynamics) {
        if (samples == null || samples.length == 0 || sampleRate <= 0) {
            return new Envelope(new int[] {0}, FRAME_MS);
        }
        int dynamicsPct = Math.max(0, Math.min(100, dynamics));
        int frameMs = frameMsFor(samples.length, sampleRate);
        int windowSamples = Math.max(1, Math.round(sampleRate * frameMs / 1000f));
        int windows = (int) Math.min(MAX_LEVELS, Math.max(1, Math.ceil(samples.length / (double) windowSamples)));

        // Pass 1: per-frame peak in dBFS.
        double[] db = new double[windows];
        for (int w = 0; w < windows; w++) {
            int start = w * windowSamples;
            int end = Math.min(samples.length, start + windowSamples);
            double peak = 0.0;
            for (int i = start; i < end; i++) {
                double magnitude = Math.abs(samples[i]);
                if (magnitude > peak) {
                    peak = magnitude;
                }
            }
            db[w] = 20.0 * Math.log10(peak + 1e-9);
        }

        double[] sorted = db.clone();
        Arrays.sort(sorted);
        double lo = percentile(sorted, MUSIC_RANGE_LOW_PCT);
        double hi = percentile(sorted, MUSIC_RANGE_HIGH_PCT);
        if (hi - lo < MUSIC_MIN_RANGE_DB) {
            hi = lo + MUSIC_MIN_RANGE_DB; // flat passage: keep a sane range
        }
        double range = hi - lo;
        double gamma = MUSIC_GAMMA_MIN + MUSIC_GAMMA_SPAN * dynamicsPct / 100.0;
        double attackAlpha = onePoleAlpha(frameMs, ATTACK_MS);
        double releaseAlpha = onePoleAlpha(frameMs,
                MUSIC_RELEASE_MS_MIN + MUSIC_RELEASE_MS_SPAN * dynamicsPct / 100.0);

        // Pass 2: range normalisation + contrast gamma + ballistics.
        int[] levels = new int[windows];
        double smoothed = 0.0;
        for (int w = 0; w < windows; w++) {
            double x = Math.max(0.0, Math.min(1.0, (db[w] - lo) / range));
            double target = Math.pow(x, gamma);
            double alpha = target > smoothed ? attackAlpha : releaseAlpha;
            smoothed += (target - smoothed) * alpha;
            levels[w] = (int) Math.round(100.0 * Math.max(0.0, Math.min(1.0, smoothed)));
        }

        fadeTail(levels);
        return new Envelope(levels, frameMs);
    }

    /**
     * Frame duration: 40 ms, promoted in 20 ms steps (60/80/100 ms) when the
     * clip is longer than {@link #MAX_LEVELS} windows would cover.
     */
    private static int frameMsFor(int sampleCount, int sampleRate) {
        double durationMs = sampleCount * 1000.0 / sampleRate;
        int frameMs = FRAME_MS;
        if (durationMs / frameMs > MAX_LEVELS) {
            frameMs = (int) Math.ceil(durationMs / MAX_LEVELS / 20.0) * 20;
            frameMs = Math.max(20, Math.min(100, frameMs));
        }
        return frameMs;
    }

    /** Nearest-rank percentile of an ascending array. */
    private static double percentile(double[] sorted, double pct) {
        if (sorted.length == 0) {
            return 0.0;
        }
        int index = (int) Math.round(pct / 100.0 * (sorted.length - 1));
        return sorted[Math.max(0, Math.min(sorted.length - 1, index))];
    }

    /** Forces the last (up to) three frames to 0 so the strip goes dark first. */
    private static void fadeTail(int[] levels) {
        int fade = Math.min(3, levels.length);
        for (int i = levels.length - fade; i < levels.length; i++) {
            levels[i] = 0;
        }
    }

    /** One-pole coefficient for a per-frame time step against a time constant. */
    private static double onePoleAlpha(int frameMs, double tauMs) {
        return 1.0 - Math.exp(-frameMs / Math.max(1.0, tauMs));
    }

    // ------------------------------------------------------------- PCM / WAV

    /** Scales {@code samples} in place so their absolute peak equals {@code targetPeak}. */
    public static void normalizePeak(float[] samples, float targetPeak) {
        if (samples == null || samples.length == 0) {
            return;
        }
        float peak = 0f;
        for (float sample : samples) {
            float magnitude = Math.abs(sample);
            if (magnitude > peak) {
                peak = magnitude;
            }
        }
        if (peak < 1e-6f) {
            return; // silence, nothing to scale
        }
        float scale = Math.max(0.01f, Math.min(1f, targetPeak)) / peak;
        if (Math.abs(scale - 1f) < 1e-4f) {
            return;
        }
        for (int i = 0; i < samples.length; i++) {
            samples[i] *= scale;
        }
    }

    /**
     * Reads a PCM16 mono WAV into float samples (-1..1).
     *
     * <p>Accepts plain PCM and WAVE_FORMAT_EXTENSIBLE headers; only the
     * {@code fmt }/{@code data} chunks are used, so extra chunks are ignored.
     */
    public static Audio readWav(InputStream in) throws IOException {
        byte[] wav = readFully(in);
        if (wav.length < 44 || !asciiEquals(wav, 0, "RIFF") || !asciiEquals(wav, 8, "WAVE")) {
            throw new IOException("Not a RIFF/WAVE file");
        }
        int sampleRate = 0;
        int channels = 0;
        int bits = 0;
        int dataOffset = -1;
        int dataLength = 0;

        int pos = 12;
        while (pos + 8 <= wav.length) {
            int chunkSize = le32(wav, pos + 4);
            if (chunkSize < 0) {
                break;
            }
            if (asciiEquals(wav, pos, "fmt ")) {
                if (pos + 8 + 16 > wav.length) {
                    break;
                }
                channels = le16(wav, pos + 8 + 2);
                sampleRate = le32(wav, pos + 8 + 4);
                bits = le16(wav, pos + 8 + 14);
            } else if (asciiEquals(wav, pos, "data")) {
                dataOffset = pos + 8;
                dataLength = Math.min(chunkSize, Math.max(0, wav.length - dataOffset));
                if (channels > 0) {
                    break; // fmt before data, nothing else needed
                }
            }
            pos += 8 + chunkSize + (chunkSize & 1);
        }

        if (sampleRate <= 0 || channels != 1 || bits != 16 || dataOffset < 0) {
            throw new IOException("Unsupported WAV (need PCM16 mono), rate=" + sampleRate
                    + " channels=" + channels + " bits=" + bits);
        }
        int frames = dataLength / 2;
        if (frames == 0) {
            throw new IOException("Empty WAV data chunk");
        }
        float[] samples = new float[frames];
        for (int i = 0; i < frames; i++) {
            int lo = wav[dataOffset + i * 2] & 0xFF;
            int hi = wav[dataOffset + i * 2 + 1];
            samples[i] = ((short) ((hi << 8) | lo)) / 32768f;
        }
        return new Audio(samples, sampleRate);
    }

    private static byte[] readFully(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream(64 * 1024);
        byte[] buffer = new byte[16 * 1024];
        int read;
        while ((read = in.read(buffer)) != -1) {
            out.write(buffer, 0, read);
        }
        return out.toByteArray();
    }

    private static boolean asciiEquals(byte[] data, int offset, String tag) {
        if (offset + tag.length() > data.length) {
            return false;
        }
        for (int i = 0; i < tag.length(); i++) {
            if (data[offset + i] != tag.charAt(i)) {
                return false;
            }
        }
        return true;
    }

    private static int le16(byte[] data, int offset) {
        return (data[offset] & 0xFF) | ((data[offset + 1] & 0xFF) << 8);
    }

    private static int le32(byte[] data, int offset) {
        return (data[offset] & 0xFF)
                | ((data[offset + 1] & 0xFF) << 8)
                | ((data[offset + 2] & 0xFF) << 16)
                | ((data[offset + 3] & 0xFF) << 24);
    }

    /** Decoded mono PCM. */
    public static final class Audio {
        public final float[] samples;
        public final int sampleRate;

        Audio(float[] samples, int sampleRate) {
            this.samples = samples;
            this.sampleRate = sampleRate;
        }
    }

    /** Brightness envelope in firmware sound-effect format. */
    public static final class Envelope {
        /** 0..100 per frame, at most {@link #MAX_LEVELS} entries. */
        public final int[] levels;
        /** Frame duration in ms (20..100). */
        public final int frameMs;

        Envelope(int[] levels, int frameMs) {
            this.levels = levels;
            this.frameMs = frameMs;
        }
    }
}
