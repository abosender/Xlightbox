package com.xlightbox.control;

import android.app.Dialog;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.view.Choreographer;
import android.view.View;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AppCompatActivity;
import androidx.appcompat.widget.SwitchCompat;

import com.google.android.material.button.MaterialButton;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.Date;
import java.util.Iterator;
import java.util.Locale;
import java.util.Random;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Xlightbox control panel. Talks to the ESP32 board over its Wi-Fi AP using the
 * HTTP API v1 documented in Xlightbox/docs/api.md.
 *
 * Firmware 2.2.0 can render flow and easing curves natively; when its info
 * advertises "flow", the app sends one effect request and only runs the
 * on-screen preview locally. Older 2.0.x/2.1.x firmware is driven frame by
 * frame from the app, throttled to ~60 ms per request.
 */
public final class MainActivity extends AppCompatActivity {

    private static final String TAG = "Xlightbox";
    /** Timing instrumentation for the sound path (read with logcat -s XlightboxApi). */
    private static final String TAG_API = "XlightboxApi";
    private static final int POLL_INTERVAL_MS = 1500;
    private static final int NET_FRAME_MS = 60;
    private static final int NATIVE_DEBOUNCE_MS = 180;
    private static final int LED_COUNT = 8;

    private static final float GAMMA_MIN = 0.5f;
    private static final float GAMMA_MAX = 3.0f;
    private static final float GAMMA_STEP = 0.1f;
    private static final float DEFAULT_FLOW_GAMMA = 0.9f;
    private static final int GAMMA_MAX_PROGRESS =
            Math.round((GAMMA_MAX - GAMMA_MIN) / GAMMA_STEP);

    private static final int ANIM_NONE = 0;
    private static final int ANIM_BREATHE = 1;
    private static final int ANIM_FLOW = 2;

    /** Story clips bundled in assets/stories (story_0..2.wav, 24 kHz mono PCM16). */
    private static final String STORY_ASSET_DIR = "stories";
    /** Exactly three pre-rendered clips ship in the APK. */
    private static final int STORY_COUNT = 3;
    /** Public-domain test track for checking the sound path with music. */
    private static final String MUSIC_ASSET = "music/test_song.wav";
    private static final String MUSIC_TITLE = "The Entertainer";
    /** The board waits this long after applying the sound effect before playing. */
    private static final int SPEECH_START_DELAY_MS = 150;
    /** Fade-back after a clip: 10 brightness steps of 120 ms (~1.2 s). */
    private static final int FADE_STEPS = 10;
    private static final int FADE_STEP_MS = 120;

    private static final int[] BASIC_COLORS = {
            0xFFFFFFFF, // white
            0xFFFFD9A0, // warm white
            0xFFFF2A2A, // red
            0xFFFF7F00, // orange
            0xFFFFD400, // yellow
            0xFF00D26A, // green
            0xFF00E5FF, // cyan
            0xFF2A6BFF, // blue
            0xFF8A2BE2, // purple
            0xFFFF1A8C  // pink
    };

    private final XlightboxClient client = new XlightboxClient();
    private final ExecutorService executor = Executors.newSingleThreadExecutor();
    /** Decodes the story WAV + builds the envelope, off the HTTP/UI threads. */
    private final ExecutorService speechExecutor = Executors.newSingleThreadExecutor();
    private final ExecutorService audioExecutor = Executors.newSingleThreadExecutor();
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Random random = new Random();
    private final Runnable nativeEffectSender = this::sendNativeEffectNow;
    private final ArrayDeque<String> apiLogLines = new ArrayDeque<>();
    private final SimpleDateFormat logTime = new SimpleDateFormat("HH:mm:ss", Locale.US);
    private final Runnable envelopePreviewTick = this::previewEnvelopeFrame;
    private final Runnable finishSpeechRunnable = this::finishSpeech;

    private final int[] pixelColors = new int[LED_COUNT];
    private final int[] frameBuffer = new int[LED_COUNT];

    private View statusDot;
    private TextView statusText;
    private TextView metaText;
    private LedRingView ledRing;
    private MaterialButton randomButton;
    private LinearLayout presetColorRow;
    private TextView brightnessLabel;
    private SeekBar brightnessSeek;
    private SwitchCompat powerSwitch;
    private RadioGroup effectGroup;
    private RadioButton effectStaticRadio;
    private RadioButton effectBreatheRadio;
    private RadioButton effectFlowRadio;
    private RadioButton effectSoundRadio;
    private LinearLayout breathePanel;
    private TextView periodLabel;
    private SeekBar periodSeek;
    private TextView minLabel;
    private SeekBar minSeek;
    private TextView maxLabel;
    private SeekBar maxSeek;
    private Spinner breatheCurveSpinner;
    private LinearLayout flowPanel;
    private TextView flowSpeedLabel;
    private SeekBar flowSpeedSeek;
    private TextView trailLabel;
    private SeekBar trailSeek;
    private TextView gammaLabel;
    private SeekBar gammaSeek;
    private Spinner flowCurveSpinner;
    private MaterialButton reconnectButton;
    private TextView apiLogText;
    private android.widget.CheckBox showApiLogCheck;
    private LinearLayout apiLogContainer;
    private android.widget.ScrollView apiLogScroll;

    /** Sound-sync panel (envelope knobs + clip buttons live in the right pane). */
    private LinearLayout soundSyncPanel;
    private MaterialButton speakButton;
    private MaterialButton musicButton;
    private TextView speechStatus;
    private SeekBar dynamicsSeek;
    private TextView dynamicsLabel;
    private SeekBar releaseSeek;
    private TextView releaseLabel;
    private TextView calibrationStatus;

    private String deviceId = "";
    private String firmwareVersion = "";
    private int lastRevision = 0;
    private boolean nativeEffects = false;
    private int activeDrags = 0;
    /** True while the colour picker dialog is up (pauses state polling). */
    private boolean dialogOpen = false;
    private boolean suppressPowerCallback = false;
    private boolean suppressEffectCallback = false;
    private long suppressEffectSyncUntilMs = 0L;
    private boolean suppressGammaCallback = false;

    // Animation engine (breathing and flow are both app-driven).
    private int animMode = ANIM_NONE;
    private boolean animFrameInFlight = false;
    private int animErrorCount = 0;
    private long animStartMs = 0L;
    private long lastNetSendMs = 0L;
    private int breathePeriodMs = 2000;
    private int flowRevMs = 2000;
    private int flowTail = 5;
    private float flowGamma = DEFAULT_FLOW_GAMMA;

    // Speech (pre-rendered story WAV -> firmware sound effect).
    private AudioTrack audioTrack;
    /** Temporary sound-path probe: elapsedRealtime when track.play() returned. */
    private volatile long soundPlayMs;
    private boolean speaking = false;
    private int speechBrightness = 100;
    /** Board calibration (firmware 2.3.0+); sliders only display these. */
    private int calibrationDynamics = SpeechAudio.DYNAMICS_DEFAULT;
    private int calibrationReleaseMs = SpeechAudio.RELEASE_DEFAULT_MS;
    private boolean calibrationSet = false;
    /** True while a calibration fetch is in flight (guards duplicate requests). */
    private boolean calibrationLoading = false;
    /** Set when the link dropped so the reconnect can re-read calibration. */
    private boolean calibrationDirty = false;
    private boolean connected = false;
    private int speechResumeAnim = ANIM_NONE;
    /** Board effect captured before the temporary sound overlay (see prepareSpeech). */
    private SpeechRestore speechRestore;
    /**
     * Bumped by pause, a new clip or an error restore; a fade-back loop stops
     * as soon as it no longer matches, so no ramp survives a state change.
     */
    private volatile int speechGeneration = 0;
    /** Snapshot the running fade-back still owes the board (null when idle). */
    private volatile SpeechRestore fadeRestore;
    /** Last effect type the board is known to be running ("static"/"breathe"/"flow"). */
    private String lastEffectType = "static";
    private SpeechAudio.Envelope previewEnvelope;
    private long previewStartMs = 0L;

    private final Runnable pollRunnable = new Runnable() {
        @Override
        public void run() {
            if (!dialogOpen && animMode == ANIM_NONE && activeDrags == 0 && !speaking) {
                executor.execute(() -> {
                    try {
                        JSONObject state = client.state();
                        main.post(() -> applyState(state));
                    } catch (IOException e) {
                        main.post(() -> onNetworkError(e));
                    }
                });
            }
            main.postDelayed(this, POLL_INTERVAL_MS);
        }
    };

    private final Choreographer.FrameCallback animFrameCallback = new Choreographer.FrameCallback() {
        @Override
        public void doFrame(long frameTimeNanos) {
            if (animMode == ANIM_NONE || ledRing == null) {
                return;
            }
            long now = SystemClock.elapsedRealtime();
            computeFrameInto(frameBuffer, now);
            ledRing.setColors(frameBuffer);

            if (!nativeEffects && !dialogOpen && !animFrameInFlight && now - lastNetSendMs >= NET_FRAME_MS) {
                lastNetSendMs = now;
                animFrameInFlight = true;
                JSONObject body = pixelsBody(frameBuffer, "none");
                executor.execute(() -> {
                    try {
                        client.update(body);
                        main.post(() -> {
                            animFrameInFlight = false;
                            animErrorCount = 0;
                        });
                    } catch (IOException e) {
                        main.post(() -> {
                            animFrameInFlight = false;
                            animErrorCount++;
                            if (animErrorCount >= 10) {
                                stopAnim(false);
                                setConnected(false);
                                toast("Animation stopped: connection lost");
                            }
                        });
                    }
                });
            }
            Choreographer.getInstance().postFrameCallback(this);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);
        bindViews();
        setupCurveSpinners();
        buildPresetColors();
        ledRing.setOnLedClickListener(this::openColorPicker);
        wireControls();
        setDefaults();
        loadInitialState();
        main.postDelayed(pollRunnable, POLL_INTERVAL_MS);
    }

    private void bindViews() {
        statusDot = findViewById(R.id.statusDot);
        statusText = findViewById(R.id.statusText);
        metaText = findViewById(R.id.metaText);
        ledRing = findViewById(R.id.ledRing);
        randomButton = findViewById(R.id.randomButton);
        presetColorRow = findViewById(R.id.presetColorRow);
        brightnessLabel = findViewById(R.id.brightnessLabel);
        brightnessSeek = findViewById(R.id.brightnessSeek);
        powerSwitch = findViewById(R.id.powerSwitch);
        effectGroup = findViewById(R.id.effectGroup);
        effectStaticRadio = findViewById(R.id.effectStaticRadio);
        effectBreatheRadio = findViewById(R.id.effectBreatheRadio);
        effectFlowRadio = findViewById(R.id.effectFlowRadio);
        effectSoundRadio = findViewById(R.id.effectSoundRadio);
        breathePanel = findViewById(R.id.breathePanel);
        periodLabel = findViewById(R.id.periodLabel);
        periodSeek = findViewById(R.id.periodSeek);
        minLabel = findViewById(R.id.minLabel);
        minSeek = findViewById(R.id.minSeek);
        maxLabel = findViewById(R.id.maxLabel);
        maxSeek = findViewById(R.id.maxSeek);
        flowPanel = findViewById(R.id.flowPanel);
        flowSpeedLabel = findViewById(R.id.flowSpeedLabel);
        flowSpeedSeek = findViewById(R.id.flowSpeedSeek);
        trailLabel = findViewById(R.id.trailLabel);
        trailSeek = findViewById(R.id.trailSeek);
        gammaLabel = findViewById(R.id.gammaLabel);
        gammaSeek = findViewById(R.id.gammaSeek);
        breatheCurveSpinner = findViewById(R.id.breatheCurveSpinner);
        flowCurveSpinner = findViewById(R.id.flowCurveSpinner);
        reconnectButton = findViewById(R.id.reconnectButton);
        apiLogText = findViewById(R.id.apiLogText);
        showApiLogCheck = findViewById(R.id.showApiLogCheck);
        apiLogContainer = findViewById(R.id.apiLogContainer);
        apiLogScroll = findViewById(R.id.apiLogScroll);
        soundSyncPanel = findViewById(R.id.soundSyncPanel);
        speakButton = findViewById(R.id.speakButton);
        musicButton = findViewById(R.id.musicButton);
        speechStatus = findViewById(R.id.speechStatus);
        dynamicsSeek = findViewById(R.id.dynamicsSeek);
        dynamicsLabel = findViewById(R.id.dynamicsLabel);
        releaseSeek = findViewById(R.id.releaseSeek);
        releaseLabel = findViewById(R.id.releaseLabel);
        calibrationStatus = findViewById(R.id.calibrationStatus);
    }

    private void buildPresetColors() {
        presetColorRow.removeAllViews();
        int size = dp(40);
        int margin = dp(5);
        for (int color : BASIC_COLORS) {
            View dot = new View(this);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(size, size);
            lp.setMargins(margin, margin, margin, margin);
            dot.setLayoutParams(lp);
            GradientDrawable background = new GradientDrawable();
            background.setShape(GradientDrawable.OVAL);
            background.setColor(color);
            background.setStroke(dp(1), 0x55FFFFFF);
            dot.setBackground(background);
            dot.setClickable(true);
            dot.setOnClickListener(v -> applySolidColor(color));
            presetColorRow.addView(dot);
        }
    }

    private void setDefaults() {
        for (int i = 0; i < LED_COUNT; i++) {
            pixelColors[i] = 0xFFFFAA46;
        }
        ledRing.setColors(pixelColors);
        brightnessSeek.setProgress(43);
        brightnessLabel.setText("43%");
        breathePeriodMs = 1500;
        periodSeek.setProgress(periodToProgress(breathePeriodMs));
        periodLabel.setText(formatPeriod(breathePeriodMs));
        minSeek.setProgress(0);
        minLabel.setText("0%");
        maxSeek.setProgress(100);
        maxLabel.setText("100%");
        flowRevMs = 1000;
        flowSpeedSeek.setProgress(flowToProgress(flowRevMs));
        flowSpeedLabel.setText(formatRevolution(flowRevMs));
        flowTail = 4;
        trailSeek.setProgress(flowTail - 1);
        trailLabel.setText(formatTrail(flowTail));
        flowGamma = DEFAULT_FLOW_GAMMA;
        gammaSeek.setProgress(progressOfGamma(flowGamma));
        gammaLabel.setText(formatGamma(flowGamma));
        applyCalibrationDefaults();
        suppressPowerCallback = true;
        powerSwitch.setChecked(true);
        suppressPowerCallback = false;
    }

    private void wireControls() {
        brightnessSeek.setOnSeekBarChangeListener(new SimpleSeekListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                brightnessLabel.setText(progress + "%");
            }

            @Override
            public void onStartTrackingTouch(SeekBar seekBar) {
                activeDrags++;
            }

            @Override
            public void onStopTrackingTouch(SeekBar seekBar) {
                activeDrags = Math.max(0, activeDrags - 1);
                sendBrightness(seekBar.getProgress());
            }
        });

        powerSwitch.setOnCheckedChangeListener((buttonView, isChecked) -> {
            if (suppressPowerCallback) {
                return;
            }
            if (isChecked && animMode != ANIM_NONE) {
                animStartMs = SystemClock.elapsedRealtime();
            }
            sendPower(isChecked);
        });

        effectGroup.setOnCheckedChangeListener((group, checkedId) -> {
            if (suppressEffectCallback) {
                return;
            }
            if (checkedId == R.id.effectSoundRadio) {
                // Sound is a transient overlay: show its panel and leave the
                // board's animation exactly as it is - no effect POST here.
                showEffectPanels("sound");
                return;
            }
            if (checkedId == R.id.effectBreatheRadio) {
                soundSyncPanel.setVisibility(View.GONE);
                startBreatheAnim();
            } else if (checkedId == R.id.effectFlowRadio) {
                soundSyncPanel.setVisibility(View.GONE);
                startFlowAnim();
            } else {
                stopAnim(false);
                showEffectPanels("static");
                sendBaseStatic("now");
            }
        });

        periodSeek.setOnSeekBarChangeListener(new SimpleSeekListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                breathePeriodMs = periodFromProgress(progress);
                periodLabel.setText(formatPeriod(breathePeriodMs));
                if (fromUser) {
                    scheduleNativeEffect();
                }
            }
        });

        minSeek.setOnSeekBarChangeListener(new SimpleSeekListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                minLabel.setText(progress + "%");
                if (progress > maxSeek.getProgress()) {
                    maxSeek.setProgress(progress);
                }
                if (fromUser) {
                    scheduleNativeEffect();
                }
            }
        });

        maxSeek.setOnSeekBarChangeListener(new SimpleSeekListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                maxLabel.setText(progress + "%");
                if (progress < minSeek.getProgress()) {
                    minSeek.setProgress(progress);
                }
                if (fromUser) {
                    scheduleNativeEffect();
                }
            }
        });

        flowSpeedSeek.setOnSeekBarChangeListener(new SimpleSeekListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                int newRev = flowFromProgress(progress);
                flowSpeedLabel.setText(formatRevolution(newRev));
                if (animMode == ANIM_FLOW) {
                    int oldRev = Math.max(500, flowRevMs);
                    long now = SystemClock.elapsedRealtime();
                    float phase = ((now - animStartMs) % oldRev) / (float) oldRev;
                    flowRevMs = newRev;
                    animStartMs = now - (long) (phase * newRev);
                } else {
                    flowRevMs = newRev;
                }
                if (fromUser) {
                    scheduleNativeEffect();
                }
            }
        });

        trailSeek.setOnSeekBarChangeListener(new SimpleSeekListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                flowTail = progress + 1;
                trailLabel.setText(formatTrail(flowTail));
                if (fromUser) {
                    scheduleNativeEffect();
                }
            }
        });

        gammaSeek.setOnSeekBarChangeListener(new SimpleSeekListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                if (suppressGammaCallback) {
                    return;
                }
                flowGamma = gammaOfProgress(progress);
                gammaLabel.setText(formatGamma(flowGamma));
                if (fromUser) {
                    refreshFlowPreview();
                    scheduleNativeEffect();
                }
            }
        });

        randomButton.setOnClickListener(v -> applyRandomRainbow());
        reconnectButton.setOnClickListener(v -> loadInitialState());

        // Sound-sync panel: Dynamics / Release are board calibration values
        // (firmware 2.3.0+). The sliders only display them - read-only.
        dynamicsSeek.setEnabled(false);
        dynamicsSeek.setAlpha(0.4f);
        releaseSeek.setEnabled(false);
        releaseSeek.setAlpha(0.4f);
        showCalibrationOnSliders();

        speakButton.setOnClickListener(v -> speak());
        musicButton.setOnClickListener(v -> playMusic());

        showApiLogCheck.setOnCheckedChangeListener((buttonView, isChecked) -> {
            apiLogContainer.setVisibility(isChecked ? android.view.View.VISIBLE : android.view.View.GONE);
            if (isChecked) {
                apiLogScroll.post(() -> apiLogScroll.fullScroll(android.view.View.FOCUS_DOWN));
            }
        });
    }

    // ---------------------------------------------------------------- animation

    /**
     * Shows only the panel that belongs to {@code type} ("static", "breathe",
     * "flow" or "sound"). Purely visual: never posts to the board.
     */
    private void showEffectPanels(String type) {
        soundSyncPanel.setVisibility("sound".equals(type) ? View.VISIBLE : View.GONE);
        breathePanel.setVisibility("breathe".equals(type) ? View.VISIBLE : View.GONE);
        flowPanel.setVisibility("flow".equals(type) ? View.VISIBLE : View.GONE);
    }

    /**
     * Moves the effect radio back to {@code type} without firing the listener
     * (so no board POST) and syncs panel visibility. Used when a sound clip
     * hands the previous effect back.
     */
    private void selectEffectRadio(String type) {
        RadioButton target;
        if ("breathe".equals(type)) {
            target = effectBreatheRadio;
        } else if ("flow".equals(type)) {
            target = effectFlowRadio;
        } else if ("static".equals(type)) {
            target = effectStaticRadio;
        } else {
            return;
        }
        suppressEffectCallback = true;
        target.setChecked(true);
        suppressEffectCallback = false;
        showEffectPanels(type);
    }

    private void startBreatheAnim() {
        stopAnim(false);
        breathePanel.setVisibility(View.VISIBLE);
        flowPanel.setVisibility(View.GONE);
        animMode = ANIM_BREATHE;
        animStartMs = SystemClock.elapsedRealtime();
        animErrorCount = 0;
        if (nativeEffects) {
            sendNativeEffectNow();
        } else {
            sendEffectStaticNone();
        }
        startAnimLoop();
    }

    private void startFlowAnim() {
        stopAnim(false);
        flowPanel.setVisibility(View.VISIBLE);
        breathePanel.setVisibility(View.GONE);
        animMode = ANIM_FLOW;
        animStartMs = SystemClock.elapsedRealtime();
        animErrorCount = 0;
        if (nativeEffects) {
            sendNativeEffectNow();
        } else {
            sendEffectStaticNone();
        }
        startAnimLoop();
    }

    /** Restarts the on-screen preview without changing the device effect. */
    private void startPreview(int mode) {
        stopAnimLoop();
        animMode = mode;
        animStartMs = SystemClock.elapsedRealtime();
        animErrorCount = 0;
        if (mode == ANIM_BREATHE) {
            breathePanel.setVisibility(View.VISIBLE);
            flowPanel.setVisibility(View.GONE);
        } else {
            flowPanel.setVisibility(View.VISIBLE);
            breathePanel.setVisibility(View.GONE);
        }
        startAnimLoop();
    }

    private void stopAnim(boolean restoreBase) {
        main.removeCallbacks(nativeEffectSender);
        animMode = ANIM_NONE;
        animFrameInFlight = false;
        stopAnimLoop();
        if (restoreBase) {
            ledRing.setColors(pixelColors);
            sendBaseStatic("none");
        }
    }

    private void startAnimLoop() {
        Choreographer choreographer = Choreographer.getInstance();
        choreographer.removeFrameCallback(animFrameCallback);
        lastNetSendMs = 0L;
        choreographer.postFrameCallback(animFrameCallback);
    }

    private void stopAnimLoop() {
        Choreographer.getInstance().removeFrameCallback(animFrameCallback);
    }

    private void computeFrameInto(int[] out, long now) {
        if (animMode == ANIM_FLOW) {
            int rev = Math.max(500, flowRevMs);
            float t = ((now - animStartMs) % rev) / (float) rev;
            float head = ease(curveOf(flowCurveSpinner), t) * LED_COUNT;
            CometFlow.frameInto(pixelColors, head, flowTail, flowGamma, out);
        } else {
            int period = Math.max(500, breathePeriodMs);
            float t = ((now - animStartMs) % period) / (float) period;
            float u = t < 0.5f ? t * 2f : (1f - t) * 2f;
            float factor = breatheFactor(u);
            for (int i = 0; i < LED_COUNT; i++) {
                out[i] = CometFlow.scale(pixelColors[i], factor);
            }
        }
    }

    private void sendEffectStaticNone() {
        try {
            sendUpdate(new JSONObject()
                    .put("effect", new JSONObject().put("type", "static"))
                    .put("save", "none"));
            lastEffectType = "static";
        } catch (JSONException ignored) {
            // Cannot happen with these keys.
        }
    }

    /** Mirrors a flow effect object's parameters into the app's saved fields + widgets. */
    private void applyFlowParams(JSONObject effect) {
        int periodMs = Math.max(500, effect.optInt("periodMs", flowRevMs));
        flowRevMs = periodMs;
        flowSpeedSeek.setProgress(flowToProgress(periodMs));
        flowSpeedLabel.setText(formatRevolution(flowFromProgress(flowSpeedSeek.getProgress())));
        int tail = clamp(effect.optInt("tail", flowTail), 1, LED_COUNT);
        flowTail = tail;
        trailSeek.setProgress(tail - 1);
        trailLabel.setText(formatTrail(tail));
        float gamma = clampGamma((float) effect.optDouble("gamma", DEFAULT_FLOW_GAMMA));
        flowGamma = gamma;
        suppressGammaCallback = true;
        gammaSeek.setProgress(progressOfGamma(gamma));
        suppressGammaCallback = false;
        gammaLabel.setText(formatGamma(gamma));
    }

    private void sendNativeEffectNow() {
        if (!nativeEffects || animMode == ANIM_NONE) {
            return;
        }
        try {
            JSONObject effect = new JSONObject()
                    .put("type", animMode == ANIM_BREATHE ? "breathe" : "flow")
                    .put("periodMs", animMode == ANIM_BREATHE ? breathePeriodMs : flowRevMs)
                    .put("curve", curveName(curveOf(animMode == ANIM_BREATHE
                            ? breatheCurveSpinner : flowCurveSpinner)));
            if (animMode == ANIM_BREATHE) {
                effect.put("minPercent", minSeek.getProgress());
                effect.put("maxPercent", maxSeek.getProgress());
            } else {
                effect.put("tail", flowTail);
                effect.put("gamma", roundedGamma());
            }
            JSONObject body = pixelsBody(pixelColors, "auto");
            body.put("effect", effect);
            lastEffectType = animMode == ANIM_BREATHE ? "breathe" : "flow";
            sendEffectUpdate(body);
        } catch (JSONException ignored) {
            // Cannot happen with these keys.
        }
    }

    private void scheduleNativeEffect() {
        if (!nativeEffects || animMode == ANIM_NONE) {
            return;
        }
        if (SystemClock.elapsedRealtime() < suppressEffectSyncUntilMs) {
            return;
        }
        main.removeCallbacks(nativeEffectSender);
        main.postDelayed(nativeEffectSender, NATIVE_DEBOUNCE_MS);
    }

    private void sendEffectUpdate(JSONObject body) {
        logRawBody(body);
        logApi("POST /api/v1/state (native) " + describeBody(body));
        executor.execute(() -> {
            try {
                JSONObject result = client.update(body);
                main.post(() -> {
                    int revision = result.optInt("revision", -1);
                    logApi("200 rev " + revision);
                    if (revision >= 0) {
                        lastRevision = revision;
                        updateMeta(lastRevision);
                    }
                });
            } catch (XlightboxHttpException e) {
                main.post(() -> {
                    logApi("HTTP " + e.status + " " + errorMessage(e));
                    toast(errorMessage(e));
                });
            } catch (IOException e) {
                main.post(() -> {
                    logApi("ERR " + e.getMessage());
                    onNetworkError(e);
                });
            }
        });
    }

    private static String curveName(Curve curve) {
        switch (curve) {
            case EASE_IN:
                return "easeIn";
            case EASE_OUT:
                return "easeOut";
            case EASE_IN_OUT:
                return "easeInOut";
            case COSINE:
                return "cosine";
            case LINEAR:
            default:
                return "linear";
        }
    }

    private static void selectCurve(Spinner spinner, String name) {
        int index = 4;
        if ("linear".equals(name)) {
            index = 0;
        } else if ("easeIn".equals(name)) {
            index = 1;
        } else if ("easeOut".equals(name)) {
            index = 2;
        } else if ("easeInOut".equals(name)) {
            index = 3;
        }
        spinner.setSelection(index, false);
    }

    private float breatheFactor(float triangle) {
        float min = minSeek.getProgress() / 100f;
        float max = maxSeek.getProgress() / 100f;
        return min + (max - min) * ease(curveOf(breatheCurveSpinner), triangle);
    }

    private enum Curve {
        LINEAR, EASE_IN, EASE_OUT, EASE_IN_OUT, COSINE
    }

    private static Curve curveOf(Spinner spinner) {
        int position = spinner.getSelectedItemPosition();
        Curve[] values = Curve.values();
        return (position >= 0 && position < values.length) ? values[position] : Curve.LINEAR;
    }

    private void setupCurveSpinners() {
        breatheCurveSpinner.setAdapter(curveAdapter());
        flowCurveSpinner.setAdapter(curveAdapter());
        breatheCurveSpinner.setSelection(4); // Cosine
        flowCurveSpinner.setSelection(0);    // Linear
        AdapterView.OnItemSelectedListener curveListener = new AdapterView.OnItemSelectedListener() {
            @Override
            public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
                scheduleNativeEffect();
            }

            @Override
            public void onNothingSelected(AdapterView<?> parent) {
            }
        };
        breatheCurveSpinner.setOnItemSelectedListener(curveListener);
        flowCurveSpinner.setOnItemSelectedListener(curveListener);
    }

    private ArrayAdapter<CharSequence> curveAdapter() {
        ArrayAdapter<CharSequence> adapter = ArrayAdapter.createFromResource(
                this, R.array.curves, R.layout.spinner_item);
        adapter.setDropDownViewResource(R.layout.spinner_dropdown_item);
        return adapter;
    }

    private static float ease(Curve curve, float t) {
        if (t < 0f) {
            t = 0f;
        } else if (t > 1f) {
            t = 1f;
        }
        switch (curve) {
            case EASE_IN:
                return t * t * t;
            case EASE_OUT: {
                float u = 1f - t;
                return 1f - u * u * u;
            }
            case EASE_IN_OUT: {
                if (t < 0.5f) {
                    return 4f * t * t * t;
                }
                float u = 1f - t;
                return 1f - 4f * u * u * u;
            }
            case COSINE:
                return (float) ((1.0 - Math.cos(Math.PI * t)) / 2.0);
            case LINEAR:
            default:
                return t;
        }
    }

    // ---------------------------------------------------------------- calibration

    /** One reading from {@code GET /api/v1/calibration} (firmware 2.3.0+). */
    private static final class Calibration {
        final boolean calibrated;
        final int dynamics;
        final int releaseMs;

        Calibration(boolean calibrated, int dynamics, int releaseMs) {
            this.calibrated = calibrated;
            this.dynamics = dynamics;
            this.releaseMs = releaseMs;
        }
    }

    /** Envelope dynamics: the board's value when calibrated, else the default. */
    private int effectiveDynamics() {
        return calibrationSet ? calibrationDynamics : SpeechAudio.DYNAMICS_DEFAULT;
    }

    /** Envelope release: the board's value when calibrated, else the default. */
    private int effectiveReleaseMs() {
        return calibrationSet ? calibrationReleaseMs : SpeechAudio.RELEASE_DEFAULT_MS;
    }

    /** Reads {@code sound.calibration} out of an /api/v1/info body, if present. */
    private static Calibration calibrationFromInfo(JSONObject info) {
        if (info == null) {
            return null;
        }
        JSONObject sound = info.optJSONObject("sound");
        return sound == null ? null : parseCalibration(sound.optJSONObject("calibration"));
    }

    private static Calibration parseCalibration(JSONObject calibration) {
        if (calibration == null) {
            return null;
        }
        int dynamics = calibration.optInt("dynamics", -1);
        int releaseMs = calibration.optInt("releaseMs", -1);
        if (dynamics < 0 || releaseMs < 0) {
            return null;
        }
        return new Calibration(calibration.optBoolean("calibrated", false), dynamics, releaseMs);
    }

    /**
     * Blocking calibration read for the executor thread: /info's
     * {@code sound.calibration} first, {@code GET /api/v1/calibration} as the
     * fallback. Returns null when the board predates 2.3.0.
     */
    private Calibration readCalibration(JSONObject info) {
        Calibration calibration = calibrationFromInfo(info);
        if (calibration != null) {
            return calibration;
        }
        try {
            return parseCalibration(client.calibration());
        } catch (Exception e) {
            return null;
        }
    }

    /** Resets the panel to the documented defaults and marks it "loading". */
    private void applyCalibrationDefaults() {
        calibrationSet = false;
        calibrationDynamics = SpeechAudio.DYNAMICS_DEFAULT;
        calibrationReleaseMs = SpeechAudio.RELEASE_DEFAULT_MS;
        showCalibrationOnSliders();
        setCalibrationStatusLoading();
    }

    /** Mirrors the calibration into the read-only sliders + value labels. */
    private void showCalibrationOnSliders() {
        dynamicsSeek.setProgress(clamp(calibrationDynamics, 0, 100));
        dynamicsLabel.setText(calibrationDynamics + "%");
        releaseSeek.setProgress(clamp(calibrationReleaseMs - SpeechAudio.RELEASE_MIN_MS, 0,
                SpeechAudio.RELEASE_MAX_MS - SpeechAudio.RELEASE_MIN_MS));
        releaseLabel.setText(calibrationReleaseMs + " ms");
    }

    private void setCalibrationStatusLoading() {
        if (calibrationStatus == null) {
            return;
        }
        calibrationStatus.setText(R.string.calibration_status_loading);
        calibrationStatus.setTextColor(getColor(R.color.text_secondary));
    }

    /**
     * Applies a calibration reading (main thread). A null reading means the
     * board does not expose one (pre-2.3.0): defaults + warning, playback stays
     * enabled.
     */
    private void applyCalibration(Calibration calibration) {
        calibrationLoading = false;
        calibrationDirty = false;
        calibrationSet = calibration != null && calibration.calibrated;
        if (calibrationSet) {
            calibrationDynamics = calibration.dynamics;
            calibrationReleaseMs = calibration.releaseMs;
        } else {
            calibrationDynamics = SpeechAudio.DYNAMICS_DEFAULT;
            calibrationReleaseMs = SpeechAudio.RELEASE_DEFAULT_MS;
        }
        showCalibrationOnSliders();
        if (calibrationSet) {
            calibrationStatus.setText(getString(R.string.calibration_status_calibrated,
                    calibrationDynamics, calibrationReleaseMs));
            calibrationStatus.setTextColor(getColor(R.color.good));
            logApi("calibration: dynamics=" + calibrationDynamics
                    + " release=" + calibrationReleaseMs + "ms");
        } else {
            calibrationStatus.setText(getString(R.string.calibration_status_unset,
                    SpeechAudio.DYNAMICS_DEFAULT, SpeechAudio.RELEASE_DEFAULT_MS));
            calibrationStatus.setTextColor(getColor(R.color.warn));
            logApi(calibration == null
                    ? "calibration: unsupported (fw < 2.3.0), defaults"
                    : "calibration: not calibrated, defaults");
        }
    }

    /** Re-reads the calibration after the link comes back. */
    private void refreshCalibration() {
        if (calibrationLoading) {
            return;
        }
        calibrationLoading = true;
        setCalibrationStatusLoading();
        executor.execute(() -> {
            JSONObject info = null;
            try {
                info = client.info();
            } catch (Exception ignored) {
                // Fall through to /calibration.
            }
            Calibration calibration = readCalibration(info);
            JSONObject finalInfo = info;
            main.post(() -> {
                if (finalInfo != null) {
                    applyInfo(finalInfo);
                }
                applyCalibration(calibration);
            });
        });
    }

    // ---------------------------------------------------------------- state sync

    private void loadInitialState() {
        setChecking();
        calibrationLoading = true;
        setCalibrationStatusLoading();
        logApi("GET /api/v1/info + /api/v1/state (+ calibration)");
        executor.execute(() -> {
            try {
                JSONObject info = null;
                try {
                    info = client.info();
                } catch (Exception ignored) {
                    // info is optional; state is the source of truth.
                }
                Calibration calibration = readCalibration(info);
                JSONObject state = client.state();
                JSONObject finalInfo = info;
                Calibration finalCalibration = calibration;
                main.post(() -> {
                    logApi("200 info + state rev " + state.optInt("revision", -1));
                    if (finalInfo != null) {
                        applyInfo(finalInfo);
                    }
                    applyCalibration(finalCalibration);
                    applyState(state);
                });
            } catch (Exception e) {
                main.post(() -> {
                    logApi("ERR " + e.getMessage());
                    onNetworkError(e);
                });
            }
        });
    }

    private void applyInfo(JSONObject info) {
        deviceId = info.optString("deviceId", "");
        firmwareVersion = info.optString("firmwareVersion", "");
        nativeEffects = false;
        JSONArray effects = info.optJSONArray("effects");
        if (effects != null) {
            for (int i = 0; i < effects.length(); i++) {
                if ("flow".equals(effects.optString(i))) {
                    nativeEffects = true;
                    break;
                }
            }
        }
        logApi("info fw=" + (firmwareVersion.isEmpty() ? "?" : firmwareVersion) + " native=" + nativeEffects);
        updateMeta(lastRevision);
    }

    private void updateMeta(int revision) {
        StringBuilder meta = new StringBuilder("rev ").append(revision);
        if (!firmwareVersion.isEmpty()) {
            meta.append(" · fw ").append(firmwareVersion);
        }
        if (!deviceId.isEmpty()) {
            meta.append(" · ").append(shortId(deviceId));
        }
        metaText.setText(meta);
    }

    private void applyState(JSONObject state) {
        if (state == null) {
            return;
        }
        setConnected(true);

        int brightness = clamp(state.optInt("brightness", brightnessSeek.getProgress()), 0, 100);
        if (activeDrags == 0) {
            brightnessSeek.setProgress(brightness);
            brightnessLabel.setText(brightness + "%");
        }

        boolean on = state.optBoolean("on", true);
        suppressPowerCallback = true;
        powerSwitch.setChecked(on);
        suppressPowerCallback = false;

        // Board truth for the restore path: what effect is actually running.
        // "sound" is the temporary overlay, so never treat it as the base effect.
        JSONObject stateEffect = state.optJSONObject("effect");
        if (stateEffect != null) {
            String stateEffectType = stateEffect.optString("type", "");
            if (!stateEffectType.isEmpty() && !"sound".equals(stateEffectType)) {
                lastEffectType = stateEffectType;
            }
        }

        // While the app drives an animation the device pixels are animation
        // frames, not the user's base palette, so never copy them back.
        if (animMode == ANIM_NONE) {
            suppressEffectSyncUntilMs = SystemClock.elapsedRealtime() + 500;
            JSONArray pixels = state.optJSONArray("pixels");
            if (pixels != null) {
                for (int i = 0; i < pixels.length(); i++) {
                    JSONObject pixel = pixels.optJSONObject(i);
                    if (pixel == null) {
                        continue;
                    }
                    int index = pixel.optInt("index", -1);
                    if (index < 0 || index >= LED_COUNT) {
                        continue;
                    }
                    try {
                        pixelColors[index] = Color.parseColor(pixel.optString("color", "#000000"));
                    } catch (IllegalArgumentException ignored) {
                        // Ignore malformed color from device.
                    }
                }
                ledRing.setColors(pixelColors);
            }

            JSONObject effect = state.optJSONObject("effect");
            String effectType = effect == null ? "static" : effect.optString("type", "static");
            boolean breathing = "breathe".equals(effectType);
            boolean flowing = "flow".equals(effectType);

            // Sound is a transient overlay the board never reports back; while
            // its radio is selected the board's base effect must not steal the
            // selection or restart a preview over the sound panel.
            boolean soundSelected = effectSoundRadio != null && effectSoundRadio.isChecked();
            if (!soundSelected) {
                suppressEffectCallback = true;
                effectBreatheRadio.setChecked(breathing);
                effectFlowRadio.setChecked(flowing);
                effectStaticRadio.setChecked(!breathing && !flowing);
                suppressEffectCallback = false;

                if (nativeEffects && effect != null && (breathing || flowing) && activeDrags == 0) {
                    selectCurve(breathing ? breatheCurveSpinner : flowCurveSpinner,
                            effect.optString("curve", "cosine"));
                    if (breathing) {
                        int minPercent = clamp(effect.optInt("minPercent", 6), 0, 100);
                        int maxPercent = clamp(effect.optInt("maxPercent", 100), 0, 100);
                        breathePeriodMs = effect.optInt("periodMs", 2000);
                        periodSeek.setProgress(periodToProgress(breathePeriodMs));
                        periodLabel.setText(formatPeriod(periodFromProgress(periodSeek.getProgress())));
                        minSeek.setProgress(minPercent);
                        minLabel.setText(minPercent + "%");
                        maxSeek.setProgress(maxPercent);
                        maxLabel.setText(maxPercent + "%");
                        startPreview(ANIM_BREATHE);
                    } else {
                        applyFlowParams(effect);
                        startPreview(ANIM_FLOW);
                    }
                } else if (!nativeEffects && effect != null && flowing && activeDrags == 0) {
                    // Firmware does not advertise native effects (e.g. /info failed)
                    // yet the board reports flow: mirror its parameters so Speak can
                    // restore that effect, without starting a local preview.
                    selectCurve(flowCurveSpinner, effect.optString("curve", "linear"));
                    applyFlowParams(effect);
                } else if (!nativeEffects && breathing && effect != null && activeDrags == 0) {
                    int periodMs = effect.optInt("periodMs", 2000);
                    int minPercent = clamp(effect.optInt("minPercent", 6), 0, 100);
                    int maxPercent = clamp(effect.optInt("maxPercent", 100), 0, 100);
                    breathePeriodMs = periodMs;
                    periodSeek.setProgress(periodToProgress(periodMs));
                    periodLabel.setText(formatPeriod(periodFromProgress(periodSeek.getProgress())));
                    minSeek.setProgress(minPercent);
                    minLabel.setText(minPercent + "%");
                    maxSeek.setProgress(maxPercent);
                    maxLabel.setText(maxPercent + "%");
                    // Firmware v2.0.x cannot ease breathe; take over with app frames.
                    startBreatheAnim();
                } else {
                    showEffectPanels("static");
                }
            }
        }

        lastRevision = state.optInt("revision", 0);
        updateMeta(lastRevision);
    }

    // ---------------------------------------------------------------- speech (story WAV -> sound effect)

    /**
     * Plays one of the three pre-rendered story clips and streams its envelope
     * to the board's temporary {@code sound} effect while the same PCM plays
     * through AudioTrack. No on-device synthesis: the clips are in assets.
     */
    private void speak() {
        if (speaking) {
            return;
        }
        String[] phrases = getResources().getStringArray(R.array.speech_phrases);
        final int index = random.nextInt(STORY_COUNT);
        String label = index < phrases.length
                ? "STORY \"" + shorten(phrases[index], 40) + "\"" : "";
        playAsset(STORY_ASSET_DIR + "/story_" + index + ".wav", label,
                getString(R.string.speak_loading), false);
    }

    /** Plays the bundled music test clip through the same sound-effect path. */
    private void playMusic() {
        playAsset(MUSIC_ASSET, "MUSIC \"" + MUSIC_TITLE + "\"",
                getString(R.string.speak_loading_music), true);
    }

    /**
     * Decodes {@code asset}, builds the envelope and plays it through the
     * firmware {@code sound} effect + AudioTrack. Shared by stories and music;
     * {@code music} selects the peak-based music mapping.
     */
    private void playAsset(String asset, String logLabel, String loadingStatus, boolean music) {
        if (speaking || !prepareSpeech(loadingStatus)) {
            return;
        }
        // Envelope follows the board's calibration; uncalibrated boards use the
        // documented defaults (playback stays enabled).
        final int dynamics = effectiveDynamics();
        final int release = effectiveReleaseMs();
        if (!logLabel.isEmpty()) {
            logApi(logLabel);
        }

        speechExecutor.execute(() -> {
            try {
                SpeechAudio.Audio audio;
                try (InputStream in = getAssets().open(asset)) {
                    audio = SpeechAudio.readWav(in);
                }
                SpeechAudio.normalizePeak(audio.samples, SpeechAudio.TARGET_PEAK);
                SpeechAudio.Envelope envelope = music
                        ? SpeechAudio.buildMusicEnvelope(audio.samples, audio.sampleRate, dynamics, release)
                        : SpeechAudio.buildEnvelope(audio.samples, audio.sampleRate, dynamics, release);
                main.post(() -> sendSoundEffect(audio, envelope, speechBrightness));
            } catch (Throwable t) {
                main.post(() -> onSpeechError(t));
            }
        });
    }

    /** Flips the UI into "speaking" state and pauses any running animation. */
    private boolean prepareSpeech(String status) {
        speechBrightness = clamp(brightnessSeek.getProgress(), 0, 100);
        // A fade-back from the previous clip belongs to that clip; the sound
        // overlay below sets its own brightness, so just cancel the ramp.
        takeFadeRestore();
        // Snapshot the board's effect (type + params + palette) before it is
        // replaced by the temporary sound effect. animMode alone is not enough:
        // it can be NONE while the board still runs native flow (e.g. when
        // /api/v1/info failed and the app thinks effects are not native).
        speechRestore = captureSpeechRestore(speechBrightness);
        speechResumeAnim = animMode;
        if (animMode != ANIM_NONE) {
            stopAnim(false); // app frames would fight the board's sound effect
        }
        main.removeCallbacks(finishSpeechRunnable);
        speaking = true;
        setSpeechButtonsEnabled(false);
        setSpeakStatus(status);
        return true;
    }

    /** Enables/disables the clip buttons (they live in the sound-sync panel). */
    private void setSpeechButtonsEnabled(boolean enabled) {
        if (speakButton != null) {
            speakButton.setEnabled(enabled);
        }
        if (musicButton != null) {
            musicButton.setEnabled(enabled);
        }
    }

    private void sendSoundEffect(SpeechAudio.Audio audio, SpeechAudio.Envelope envelope, int brightness) {
        if (!speaking) {
            return;
        }
        // Build the track before the POST: its creation cost used to be paid
        // *after* the board had already received (and started) the effect,
        // which pushed the audio start later than the LED start.
        soundPlayMs = 0;
        AudioTrack track;
        final int trackInitMs;
        try {
            long tTrack0 = SystemClock.elapsedRealtime();
            track = createAudioTrack(audio);
            trackInitMs = (int) (SystemClock.elapsedRealtime() - tTrack0);
            audioTrack = track;
        } catch (RuntimeException e) {
            Log.e(TAG, "AudioTrack failed", e);
            toast("Audio playback failed: " + e.getClass().getSimpleName());
            stopSpeech(true);
            return;
        }
        JSONObject body;
        try {
            body = new JSONObject()
                    .put("on", true)
                    .put("brightness", brightness)
                    .put("effect", new JSONObject()
                            .put("type", "sound")
                            .put("frameMs", envelope.frameMs)
                            .put("levels", levelsJson(envelope.levels))
                            .put("minPercent", 0)
                            .put("maxPercent", 100)
                            .put("startDelayMs", SPEECH_START_DELAY_MS))
                    .put("save", "none");
        } catch (JSONException e) {
            onSpeechError(e);
            return;
        }

        logRawBody(body);
        logApi("POST /api/v1/state (sound) " + describeBody(body));
        setSpeakStatus(String.format(Locale.US, "%.1f s · %d levels",
                audio.samples.length / (float) Math.max(1, audio.sampleRate), envelope.levels.length));

        // The board starts its effect when the POST reaches it and counts
        // startDelayMs from there (firmware: soundStartedMs = millis() on
        // apply), so the audio is scheduled on the *send* clock. Anchoring it
        // to the 200 instead adds the whole POST round trip, which varies from
        // ~50 ms to ~250 ms on this AP - that spread is what makes sound and
        // LEDs drift apart. startDelayMs itself stays at the API contract value.
        final int playDelayMs = (int) Math.max(0, SPEECH_START_DELAY_MS - trackInitMs);

        executor.execute(() -> {
            long tSend = SystemClock.elapsedRealtime();
            main.postDelayed(() -> startPlayback(track, audio, envelope, tSend), playDelayMs);
            try {
                JSONObject result = client.update(body);
                long tResp = SystemClock.elapsedRealtime();
                int rttMs = (int) (tResp - tSend);
                long playMs = soundPlayMs;
                Log.d(TAG_API, "sound rtt=" + rttMs + "ms trackInit=" + trackInitMs
                        + "ms playDelay=" + playDelayMs + "ms"
                        + (playMs > 0
                                ? " sinceSendToPlay=" + (playMs - tSend)
                                        + "ms skew=" + ((playMs - tResp) - SPEECH_START_DELAY_MS) + "ms"
                                : " playPending"));
                main.post(() -> {
                    int revision = result.optInt("revision", -1);
                    logApi("200 rev " + revision);
                    if (revision >= 0) {
                        lastRevision = revision;
                        updateMeta(lastRevision);
                    }
                });
            } catch (XlightboxHttpException e) {
                main.post(() -> {
                    logApi("HTTP " + e.status + " " + errorMessage(e));
                    onSpeechError(e);
                });
            } catch (IOException e) {
                main.post(() -> {
                    logApi("ERR " + e.getMessage());
                    onSpeechError(e);
                });
            }
        });
    }

    /** Builds the streaming PCM_FLOAT track used by the sound-effect path. */
    private AudioTrack createAudioTrack(SpeechAudio.Audio audio) {
        int rate = audio.sampleRate > 0 ? audio.sampleRate : SpeechAudio.SAMPLE_RATE;
        int minBuffer = AudioTrack.getMinBufferSize(rate,
                AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_FLOAT);
        int bufferBytes = Math.max(minBuffer > 0 ? minBuffer : rate, rate); // >= ~250 ms
        return new AudioTrack.Builder()
                .setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                        .build())
                .setAudioFormat(new AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_FLOAT)
                        .setSampleRate(rate)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .build())
                .setTransferMode(AudioTrack.MODE_STREAM)
                .setBufferSizeInBytes(bufferBytes)
                .build();
    }

    /** Starts the pre-built track on the schedule the board's effect uses. */
    private void startPlayback(AudioTrack track, SpeechAudio.Audio audio,
            SpeechAudio.Envelope envelope, long tSend) {
        if (!speaking || track != audioTrack) {
            releaseTrack(track);
            return;
        }
        try {
            int rate = audio.sampleRate > 0 ? audio.sampleRate : SpeechAudio.SAMPLE_RATE;
            track.setVolume(1.0f);
            long tPlayBefore = SystemClock.elapsedRealtime();
            track.play();
            long tPlayAfter = SystemClock.elapsedRealtime();
            soundPlayMs = tPlayAfter;
            Log.d(TAG_API, "sound playCall=" + (tPlayAfter - tPlayBefore)
                    + "ms sinceSend=" + (tPlayAfter - tSend) + "ms");
            startEnvelopePreview(envelope, rate);
            audioExecutor.execute(() -> {
                try {
                    track.write(audio.samples, 0, audio.samples.length, AudioTrack.WRITE_BLOCKING);
                } catch (RuntimeException e) {
                    Log.w(TAG, "audio write failed", e);
                }
            });
            long durationMs = Math.round(audio.samples.length * 1000.0 / rate);
            main.removeCallbacks(finishSpeechRunnable);
            main.postDelayed(finishSpeechRunnable, durationMs + 300);
        } catch (RuntimeException e) {
            Log.e(TAG, "AudioTrack failed", e);
            toast("Audio playback failed: " + e.getClass().getSimpleName());
            stopSpeech(true);
        }
    }

    /** Mirrors the envelope on the on-screen ring while the audio plays. */
    private void startEnvelopePreview(SpeechAudio.Envelope envelope, int rate) {
        previewEnvelope = envelope;
        previewStartMs = SystemClock.elapsedRealtime();
        main.removeCallbacks(envelopePreviewTick);
        main.post(envelopePreviewTick);
    }

    private void previewEnvelopeFrame() {
        if (!speaking || previewEnvelope == null || ledRing == null) {
            return;
        }
        int[] levels = previewEnvelope.levels;
        long elapsed = SystemClock.elapsedRealtime() - previewStartMs;
        int index = clamp((int) (elapsed / Math.max(1, previewEnvelope.frameMs)), 0, levels.length - 1);
        float factor = levels[index] / 100f;
        for (int i = 0; i < LED_COUNT; i++) {
            frameBuffer[i] = CometFlow.scale(pixelColors[i], factor);
        }
        ledRing.setColors(frameBuffer);
        main.postDelayed(envelopePreviewTick, Math.max(20, previewEnvelope.frameMs));
    }

    private void stopEnvelopePreview() {
        main.removeCallbacks(envelopePreviewTick);
        previewEnvelope = null;
        if (ledRing != null) {
            ledRing.setColors(pixelColors);
        }
    }

    private void finishSpeech() {
        main.removeCallbacks(finishSpeechRunnable);
        stopAudioTrack();
        stopEnvelopePreview();
        if (!speaking) {
            return;
        }
        speaking = false;
        setSpeechButtonsEnabled(true);
        setSpeakStatus("");
        resumeAfterSpeech();
    }

    /** Stops audio and the local preview; optionally hands the previous effect back. */
    private void stopSpeech(boolean restore) {
        main.removeCallbacks(finishSpeechRunnable);
        main.removeCallbacks(envelopePreviewTick);
        stopAudioTrack();
        // A running fade-back is skipped here: pause/error must put the board
        // back at full brightness immediately (no stuck-dark board).
        SpeechRestore fading = takeFadeRestore();
        boolean wasSpeaking = speaking;
        speaking = false;
        setSpeechButtonsEnabled(true);
        if (fading != null) {
            if (restore) {
                sendRestoreEffect(fading);
            }
            setSpeakStatus("");
        }
        if (!wasSpeaking) {
            return;
        }
        setSpeakStatus("");
        if (restore) {
            restorePreviousEffectNow();
        } else {
            speechResumeAnim = ANIM_NONE;
            speechRestore = null;
        }
    }

    private void stopAudioTrack() {
        AudioTrack track = audioTrack;
        audioTrack = null;
        releaseTrack(track);
    }

    /** Stops and releases a track; tolerates already-stopped/released ones. */
    private static void releaseTrack(AudioTrack track) {
        if (track == null) {
            return;
        }
        try {
            track.pause();
            track.flush();
            track.stop();
        } catch (RuntimeException ignored) {
            // Track may already be stopped/released.
        }
        try {
            track.release();
        } catch (RuntimeException ignored) {
            // Already released.
        }
    }

    /**
     * Hands the effect that ran before the sound overlay back to the board
     * after playback, but not abruptly: the snapshot comes back dark and a
     * 1.2 s brightness ramp brings it up. Uses the snapshot taken in
     * {@link #prepareSpeech} rather than the current radio/animMode, which can
     * drift while audio plays.
     */
    private void resumeAfterSpeech() {
        SpeechRestore restore = speechRestore;
        speechRestore = null;
        int localMode = speechResumeAnim;
        speechResumeAnim = ANIM_NONE;

        if (restore == null) {
            ledRing.setColors(pixelColors);
            return;
        }

        if (restore.animated()) {
            // The board was animating natively; it must accept native effects
            // even if /info never told us so this run.
            nativeEffects = true;
            startPreview("flow".equals(restore.type) ? ANIM_FLOW : ANIM_BREATHE);
        } else {
            ledRing.setColors(pixelColors);
            // Firmware without native effects is driven by app frames; restart
            // the loop the user had before speaking (it re-sends the static
            // effect, so the ramp still brightens the right pixels).
            if (!nativeEffects && localMode == ANIM_FLOW) {
                startFlowAnim();
            } else if (!nativeEffects && localMode == ANIM_BREATHE) {
                startBreatheAnim();
            }
        }
        fadeBackToPreviousEffect(restore);
    }

    /**
     * Immediate variant of {@link #resumeAfterSpeech} for pause/destroy/errors:
     * the snapshot is re-sent at full brightness with no ramp.
     */
    private void restorePreviousEffectNow() {
        SpeechRestore restore = speechRestore;
        speechRestore = null;
        int localMode = speechResumeAnim;
        speechResumeAnim = ANIM_NONE;

        if (restore == null) {
            return;
        }
        ledRing.setColors(pixelColors);
        if (restore.animated()) {
            nativeEffects = true;
            sendRestoreEffect(restore);
            startPreview("flow".equals(restore.type) ? ANIM_FLOW : ANIM_BREATHE);
            selectEffectRadio(restore.type);
            return;
        }
        if (!nativeEffects && localMode == ANIM_FLOW) {
            startFlowAnim();
        } else if (!nativeEffects && localMode == ANIM_BREATHE) {
            startBreatheAnim();
        } else {
            sendBaseStatic("none");
        }
        selectEffectRadio(restore.type);
    }

    /**
     * Cancels a running fade-back and returns the snapshot it still owes the
     * board (null when no fade is in flight). Bumps {@link #speechGeneration}
     * so the loop exits at its next step.
     */
    private SpeechRestore takeFadeRestore() {
        speechGeneration++;
        SpeechRestore pending = fadeRestore;
        fadeRestore = null;
        return pending;
    }

    /**
     * Puts the previous effect back dark ({@code brightness 0}) and ramps it up
     * in 10 steps of 120 ms on the speech executor. The effect is part of every
     * step, so the animation is already running while the strip brightens; the
     * last step is exactly the snapshot effect + brightness. {@code save} stays
     * "none" so nothing is written to NVS. The loop stops as soon as
     * {@link #speechGeneration} moves (pause, new clip), and those paths call
     * {@link #takeFadeRestore()} to restore the snapshot instantly instead.
     */
    private void fadeBackToPreviousEffect(SpeechRestore restore) {
        final int generation = ++speechGeneration;
        final int target = clamp(restore.brightness, 0, 100);
        lastEffectType = restore.type;
        fadeRestore = restore;
        speechExecutor.execute(() -> {
            if (!sendFadeFrame(restore, 0, generation)) {
                return;
            }
            for (int step = 1; step <= FADE_STEPS; step++) {
                if (!sleepQuietly(FADE_STEP_MS) || generation != speechGeneration) {
                    return; // pause / new clip restores the snapshot in full
                }
                int brightness = Math.round(target * step / (float) FADE_STEPS);
                if (!sendFadeFrame(restore, brightness, generation)) {
                    return;
                }
            }
            fadeRestore = null;
            main.post(() -> {
                // The fade-back is the last step of the temporary sound overlay:
                // hand the radio back to the restored effect without a new POST.
                selectEffectRadio(restore.type);
                setSpeakStatus("");
            });
        });
    }

    /** One ramp step, sent as a normal state POST so the API log stays readable. */
    private boolean sendFadeFrame(SpeechRestore restore, int brightness, int generation) {
        if (generation != speechGeneration) {
            return false;
        }
        JSONObject body;
        try {
            body = restoreBody(restore, brightness, "none");
        } catch (IllegalStateException e) {
            return false;
        }
        // logApi touches views, so it hops to the UI thread; the POST itself
        // stays on this (speech) executor.
        final JSONObject frame = body;
        main.post(() -> {
            logRawBody(frame);
            logApi("POST /api/v1/state " + describeBody(frame));
        });
        try {
            JSONObject result = client.update(body);
            int revision = result.optInt("revision", -1);
            main.post(() -> {
                logApi("200 rev " + revision);
                if (revision >= 0) {
                    lastRevision = revision;
                    updateMeta(lastRevision);
                }
            });
            return true;
        } catch (Exception e) {
            String message = errorMessage(e);
            main.post(() -> logApi("ERR fade " + message));
            return false;
        }
    }

    private static boolean sleepQuietly(long ms) {
        try {
            Thread.sleep(ms);
            return true;
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return false;
        }
    }

    /** Captures the board effect type + render parameters for the restore POST. */
    private SpeechRestore captureSpeechRestore(int brightness) {
        boolean boardAnimated = "flow".equals(lastEffectType) || "breathe".equals(lastEffectType);
        String type;
        if (animMode == ANIM_FLOW) {
            // App-driven frames mean the board itself is static unless the board
            // reports a native animated effect (e.g. /info failed this run).
            type = (nativeEffects || boardAnimated) ? "flow" : "static";
        } else if (animMode == ANIM_BREATHE) {
            type = (nativeEffects || boardAnimated) ? "breathe" : "static";
        } else if (boardAnimated) {
            type = lastEffectType; // board truth from the last poll
        } else if (nativeEffects && effectFlowRadio != null && effectFlowRadio.isChecked()) {
            type = "flow";
        } else if (nativeEffects && effectBreatheRadio != null && effectBreatheRadio.isChecked()) {
            type = "breathe";
        } else {
            type = "static";
        }

        SpeechRestore restore = new SpeechRestore(type, pixelColors, brightness);
        if ("flow".equals(type)) {
            restore.periodMs = Math.max(500, flowRevMs);
            restore.tail = clamp(flowTail, 1, LED_COUNT);
            restore.gamma = roundGamma(flowGamma);
            restore.curve = curveName(curveOf(flowCurveSpinner));
        } else if ("breathe".equals(type)) {
            restore.periodMs = Math.max(500, breathePeriodMs);
            restore.minPercent = clamp(minSeek.getProgress(), 0, 100);
            restore.maxPercent = clamp(maxSeek.getProgress(), 0, 100);
            restore.curve = curveName(curveOf(breatheCurveSpinner));
        }
        return restore;
    }

    /** Re-sends the captured effect with its saved parameters (no UI lookups). */
    private void sendRestoreEffect(SpeechRestore restore) {
        JSONObject body = restoreBody(restore, restore.brightness, "auto");
        lastEffectType = restore.type;
        logApi("restore " + restore.type + " (was overridden by sound)");
        sendEffectUpdate(body);
    }

    /**
     * Effect object with the snapshot's saved render parameters. Static effects
     * carry nothing but the type: the board rejects {@code periodMs} outside
     * 500..60000, so it must not be sent for a static restore.
     */
    private static JSONObject restoreEffect(SpeechRestore restore) throws JSONException {
        JSONObject effect = new JSONObject().put("type", restore.type);
        if ("flow".equals(restore.type)) {
            effect.put("periodMs", restore.periodMs)
                    .put("curve", restore.curve == null ? "linear" : restore.curve)
                    .put("tail", restore.tail)
                    .put("gamma", restore.gamma);
        } else if ("breathe".equals(restore.type)) {
            effect.put("periodMs", restore.periodMs)
                    .put("curve", restore.curve == null ? "linear" : restore.curve)
                    .put("minPercent", restore.minPercent)
                    .put("maxPercent", restore.maxPercent);
        }
        return effect;
    }

    /** Body that puts the board back on the snapshot effect at {@code brightness}. */
    private JSONObject restoreBody(SpeechRestore restore, int brightness, String save) {
        try {
            return pixelsBody(restore.pixels, save)
                    .put("on", true)
                    .put("brightness", clamp(brightness, 0, 100))
                    .put("effect", restoreEffect(restore));
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }

    private void onSpeechError(Throwable t) {
        String message = t.getMessage() == null ? t.getClass().getSimpleName() : t.getMessage();
        logApi("TTS error: " + message);
        toast("Speech failed: " + message);
        stopSpeech(true);
    }

    /** Clip status is shown under the clip buttons in the sound-sync panel. */
    private void setSpeakStatus(String text) {
        TextView view = speechStatus;
        if (view != null) {
            view.setText(text);
        }
    }

    private static JSONArray levelsJson(int[] levels) {
        JSONArray array = new JSONArray();
        for (int level : levels) {
            array.put(level);
        }
        return array;
    }

    private static String shorten(String text, int max) {
        return text.length() <= max ? text : text.substring(0, max) + "…";
    }

    // ---------------------------------------------------------------- user actions

    private void openColorPicker(int index) {
        try {
            Dialog dialog = ColorPickerDialog.show(this, pixelColors[index], color -> {
                pixelColors[index] = color;
                ledRing.setColors(pixelColors);
                try {
                    JSONArray pixels = new JSONArray();
                    pixels.put(new JSONObject().put("index", index).put("color", toHex(color)));
                    sendUpdate(new JSONObject().put("pixels", pixels)
                            .put("save", animMode == ANIM_NONE ? "now" : "none"));
                } catch (JSONException ignored) {
                    // Cannot happen with these keys.
                }
            });
            dialogOpen = true;
            dialog.setOnDismissListener(d -> dialogOpen = false);
        } catch (RuntimeException e) {
            Log.e(TAG, "color picker failed", e);
            toast("Could not open color picker: " + e.getClass().getSimpleName());
        }
    }

    private void applyRandomRainbow() {
        int[] palette = CometFlow.rainbow(LED_COUNT);
        System.arraycopy(palette, 0, pixelColors, 0, LED_COUNT);
        ledRing.setColors(pixelColors);
        if (animMode == ANIM_NONE) {
            sendBaseStatic("now");
        } else {
            animStartMs = SystemClock.elapsedRealtime();
            if (nativeEffects) {
                sendNativeEffectNow();
            }
        }
    }

    private void applySolidColor(int color) {
        for (int i = 0; i < LED_COUNT; i++) {
            pixelColors[i] = color;
        }
        ledRing.setColors(pixelColors);
        if (animMode == ANIM_NONE) {
            sendBaseStatic("now");
        } else {
            animStartMs = SystemClock.elapsedRealtime();
            if (nativeEffects) {
                sendNativeEffectNow();
            }
        }
    }

    private void sendBrightness(int brightness) {
        try {
            sendUpdate(new JSONObject()
                    .put("brightness", clamp(brightness, 0, 100))
                    .put("save", "now"));
        } catch (JSONException ignored) {
            // Cannot happen with these keys.
        }
    }

    private void sendPower(boolean on) {
        try {
            sendUpdate(new JSONObject().put("on", on).put("save", "now"));
        } catch (JSONException ignored) {
            // Cannot happen with these keys.
        }
    }

    private void sendBaseStatic(String save) {
        try {
            JSONObject body = pixelsBody(pixelColors, save);
            body.put("effect", new JSONObject().put("type", "static"));
            lastEffectType = "static";
            sendUpdate(body);
        } catch (JSONException ignored) {
            // Cannot happen with these keys.
        }
    }

    private JSONObject pixelsBody(int[] colors, String save) {
        try {
            JSONArray pixels = new JSONArray();
            for (int i = 0; i < colors.length; i++) {
                pixels.put(new JSONObject().put("index", i).put("color", toHex(colors[i])));
            }
            return new JSONObject().put("pixels", pixels).put("save", save);
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }

    private void logApi(String line) {
        String stamped = logTime.format(new Date()) + "  " + line;
        apiLogLines.addLast(stamped);
        while (apiLogLines.size() > 10) {
            apiLogLines.removeFirst();
        }
        if (apiLogText == null) {
            return;
        }
        StringBuilder out = new StringBuilder();
        for (String entry : apiLogLines) {
            if (out.length() > 0) {
                out.append('\n');
            }
            out.append(entry);
        }
        apiLogText.setText(out);
        if (apiLogScroll != null && showApiLogCheck != null && showApiLogCheck.isChecked()) {
            apiLogScroll.post(() -> apiLogScroll.fullScroll(android.view.View.FOCUS_DOWN));
        }
    }

    private static String describeBody(JSONObject body) {
        try {
            JSONObject view = new JSONObject();
            Iterator<String> keys = body.keys();
            while (keys.hasNext()) {
                String key = keys.next();
                if ("pixels".equals(key)) {
                    JSONArray pixels = body.optJSONArray(key);
                    view.put(key, (pixels == null ? 0 : pixels.length()) + " px");
                } else if ("effect".equals(key)) {
                    view.put(key, summarizeEffect(body.optJSONObject(key)));
                } else {
                    view.put(key, body.get(key));
                }
            }
            return view.toString();
        } catch (JSONException e) {
            return body.toString();
        }
    }

    /** Keeps the API log short: sound envelopes become {@code "levels":N}. */
    private static Object summarizeEffect(JSONObject effect) {
        if (effect == null) {
            return JSONObject.NULL;
        }
        try {
            JSONArray levels = effect.optJSONArray("levels");
            if (levels == null) {
                return effect;
            }
            JSONObject view = new JSONObject(effect.toString());
            view.put("levels", levels.length());
            return view;
        } catch (JSONException e) {
            return effect.toString();
        }
    }

    private static void logRawBody(JSONObject body) {
        String json = body.toString();
        Log.d("XlightboxApi", "POST " + json.getBytes(StandardCharsets.UTF_8).length + "B " + json);
    }

    private void sendUpdate(JSONObject body) {
        logRawBody(body);
        logApi("POST /api/v1/state " + describeBody(body));
        executor.execute(() -> {
            try {
                JSONObject result = client.update(body);
                main.post(() -> {
                    int revision = result.optInt("revision", -1);
                    logApi("200 rev " + revision);
                    if (revision >= 0) {
                        lastRevision = revision;
                    }
                    applyState(result);
                });
            } catch (XlightboxHttpException e) {
                main.post(() -> {
                    logApi("HTTP " + e.status + " " + errorMessage(e));
                    if (e.status == 503 && e.body != null) {
                        applyState(e.body);
                        toast(getString(R.string.saved_pending) + ": applied but saving failed");
                    } else {
                        toast(errorMessage(e));
                    }
                });
            } catch (IOException e) {
                main.post(() -> {
                    logApi("ERR " + e.getMessage());
                    onNetworkError(e);
                });
            }
        });
    }

    private void setChecking() {
        statusDot.setBackgroundTintList(ColorStateList.valueOf(0xFFFFC046));
        statusText.setText(R.string.status_checking);
    }

    private void setConnected(boolean connected) {
        boolean wasConnected = this.connected;
        this.connected = connected;
        statusDot.setBackgroundTintList(ColorStateList.valueOf(
                connected ? 0xFF4CD07D : 0xFFFF5C5C));
        statusText.setText(connected ? R.string.status_connected : R.string.status_disconnected);
        if (!connected) {
            calibrationDirty = true;
        } else if (!wasConnected && calibrationDirty) {
            refreshCalibration();
        }
    }

    private void onNetworkError(Exception e) {
        calibrationDirty = true;
        setConnected(false);
        if (e instanceof XlightboxHttpException) {
            toast(errorMessage(e));
        }
    }

    private String errorMessage(Exception e) {
        if (e instanceof XlightboxHttpException) {
            XlightboxHttpException http = (XlightboxHttpException) e;
            if (http.body != null) {
                JSONObject error = http.body.optJSONObject("error");
                if (error != null) {
                    String message = error.optString("message", "");
                    String code = error.optString("code", "");
                    if (!message.isEmpty()) {
                        return code.isEmpty() ? message : code + ": " + message;
                    }
                }
            }
            return "HTTP " + http.status;
        }
        String message = e.getMessage();
        return message == null ? "Connection failed" : message;
    }

    private void toast(String message) {
        Toast.makeText(this, message, Toast.LENGTH_SHORT).show();
    }

    @Override
    protected void onPause() {
        super.onPause();
        main.removeCallbacks(pollRunnable);
        main.removeCallbacks(nativeEffectSender);
        stopSpeech(true); // silence audio and hand the effect back to the board
        if (animMode != ANIM_NONE) {
            // Native effects keep running on the board; only the preview stops.
            stopAnim(!nativeEffects);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        main.removeCallbacks(pollRunnable);
        main.postDelayed(pollRunnable, POLL_INTERVAL_MS);
        if (animMode != ANIM_NONE) {
            return;
        }
        if (effectFlowRadio != null && effectFlowRadio.isChecked()) {
            if (nativeEffects) {
                startPreview(ANIM_FLOW);
            } else {
                startFlowAnim();
            }
        } else if (effectBreatheRadio != null && effectBreatheRadio.isChecked()) {
            if (nativeEffects) {
                startPreview(ANIM_BREATHE);
            } else {
                startBreatheAnim();
            }
        }
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        main.removeCallbacks(pollRunnable);
        stopSpeech(false);
        stopAnimLoop();
        executor.shutdownNow();
        speechExecutor.shutdownNow();
        audioExecutor.shutdownNow();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private static int clamp(int value, int min, int max) {
        return Math.max(min, Math.min(max, value));
    }

    private static int periodToProgress(int periodMs) {
        return clamp((periodMs - 500) / 500, 0, 9);
    }

    private static int periodFromProgress(int progress) {
        return 500 + progress * 500;
    }

    private static int flowToProgress(int revMs) {
        return clamp((revMs - 500) / 500, 0, 5);
    }

    private static int flowFromProgress(int progress) {
        return 500 + progress * 500;
    }

    private static String formatPeriod(int periodMs) {
        return String.format(Locale.US, "%.1f s", periodMs / 1000.0);
    }

    private static String formatRevolution(int revMs) {
        return String.format(Locale.US, "%.1f s/loop", revMs / 1000.0);
    }

    private static String formatTrail(int tail) {
        return tail + (tail == 1 ? " LED" : " LEDs");
    }

    private static float gammaOfProgress(int progress) {
        return clampGamma(GAMMA_MIN + Math.max(0, Math.min(progress, GAMMA_MAX_PROGRESS)) * GAMMA_STEP);
    }

    private static int progressOfGamma(float gamma) {
        return clamp(Math.round((clampGamma(gamma) - GAMMA_MIN) / GAMMA_STEP), 0, GAMMA_MAX_PROGRESS);
    }

    private static float clampGamma(float gamma) {
        if (Float.isNaN(gamma)) {
            return DEFAULT_FLOW_GAMMA;
        }
        return Math.max(GAMMA_MIN, Math.min(GAMMA_MAX, gamma));
    }

    private static String formatGamma(float gamma) {
        return String.format(Locale.US, "%.1f", gamma);
    }

    /** One-decimal value for the API payload (avoids float noise like 1.8000001). */
    private double roundedGamma() {
        return Math.round(flowGamma * 10.0) / 10.0;
    }

    /** One-decimal gamma for a captured effect snapshot. */
    private static double roundGamma(float gamma) {
        return Math.round(clampGamma(gamma) * 10.0) / 10.0;
    }

    /** Redraws the local flow preview with the new gamma without restarting its phase. */
    private void refreshFlowPreview() {
        if (animMode != ANIM_FLOW || ledRing == null) {
            return;
        }
        computeFrameInto(frameBuffer, SystemClock.elapsedRealtime());
        ledRing.setColors(frameBuffer);
    }

    private static String toHex(int color) {
        return String.format(Locale.US, "#%06X", 0xFFFFFF & color);
    }

    private static String shortId(String id) {
        return id.length() > 8 ? id.substring(0, 8) : id;
    }

    /**
     * Effect state captured before the temporary {@code sound} overlay so it can
     * be replayed verbatim afterwards (type, render params, palette, brightness).
     */
    private static final class SpeechRestore {
        final String type;
        final int[] pixels;
        final int brightness;
        int periodMs;
        int minPercent;
        int maxPercent;
        int tail;
        double gamma;
        String curve;

        SpeechRestore(String type, int[] pixels, int brightness) {
            this.type = type;
            this.pixels = pixels.clone();
            this.brightness = brightness;
        }

        boolean animated() {
            return "flow".equals(type) || "breathe".equals(type);
        }
    }

    /** SeekBar listener with no-op defaults. */
    private abstract static class SimpleSeekListener implements SeekBar.OnSeekBarChangeListener {
        @Override
        public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
        }

        @Override
        public void onStartTrackingTouch(SeekBar seekBar) {
        }

        @Override
        public void onStopTrackingTouch(SeekBar seekBar) {
        }
    }
}
