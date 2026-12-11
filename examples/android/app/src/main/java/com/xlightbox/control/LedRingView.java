package com.xlightbox.control;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.View;

import androidx.annotation.Nullable;

/**
 * Draws all 8 LEDs in a single custom View laid out like the physical ring.
 *
 * One View means one invalidate per animation frame (instead of 8 child views),
 * and onDraw allocates nothing, so the 60fps preview stays smooth on the QCS8550.
 */
public class LedRingView extends View {
    private static final int COUNT = 8;
    private static final String[] LABELS = {"0", "1", "2", "3", "4", "5", "6", "7"};

    public interface OnLedClickListener {
        void onLedClick(int index);
    }

    private final int[] colors = new int[COUNT];
    private final Paint haloPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint ringPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final float[] centerX = new float[COUNT];
    private final float[] centerY = new float[COUNT];
    private final float[] radius = new float[COUNT];

    private float trackX;
    private float trackY;
    private float trackRadius;
    private OnLedClickListener listener;

    public LedRingView(Context context) {
        super(context);
        init();
    }

    public LedRingView(Context context, @Nullable AttributeSet attrs) {
        super(context, attrs);
        init();
    }

    private void init() {
        setClickable(true);
        setFocusable(true);
        for (int i = 0; i < COUNT; i++) {
            colors[i] = 0xFFFFAA46;
        }
        haloPaint.setStyle(Paint.Style.FILL);
        ringPaint.setStyle(Paint.Style.STROKE);
        fillPaint.setStyle(Paint.Style.FILL);
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setFakeBoldText(true);
        trackPaint.setStyle(Paint.Style.STROKE);
        trackPaint.setColor(0xFF2A3140);
        trackPaint.setStrokeWidth(dp(2));
    }

    public void setOnLedClickListener(OnLedClickListener listener) {
        this.listener = listener;
    }

    /** Replaces all colors and asks for a vsync-aligned redraw. */
    public void setColors(int[] source) {
        System.arraycopy(source, 0, colors, 0, COUNT);
        postInvalidateOnAnimation();
    }

    public void setColor(int color) {
        for (int i = 0; i < COUNT; i++) {
            colors[i] = color;
        }
        postInvalidateOnAnimation();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        trackX = w / 2f;
        trackY = h / 2f;
        float outer = Math.min(w, h) / 2f - dp(8);
        float cell = Math.min(dp(38), outer * 0.26f);
        trackRadius = Math.max(1f, outer - cell);
        for (int i = 0; i < COUNT; i++) {
            double angle = Math.toRadians(-90 + i * 45);
            centerX[i] = trackX + (float) (trackRadius * Math.cos(angle));
            centerY[i] = trackY + (float) (trackRadius * Math.sin(angle));
            radius[i] = cell;
        }
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        if (trackRadius <= 1f) {
            return;
        }
        canvas.drawCircle(trackX, trackY, trackRadius, trackPaint);

        for (int i = 0; i < COUNT; i++) {
            float cx = centerX[i];
            float cy = centerY[i];
            float r = radius[i];

            haloPaint.setColor((colors[i] & 0x00FFFFFF) | 0x33000000);
            canvas.drawCircle(cx, cy, r * 1.55f, haloPaint);

            ringPaint.setStrokeWidth(dp(2));
            ringPaint.setColor(0xFF3A4252);
            canvas.drawCircle(cx, cy, r, ringPaint);

            fillPaint.setColor(colors[i]);
            canvas.drawCircle(cx, cy, Math.max(0f, r - dp(1)), fillPaint);

            int cr = Color.red(colors[i]);
            int cg = Color.green(colors[i]);
            int cb = Color.blue(colors[i]);
            double luminance = 0.299 * cr + 0.587 * cg + 0.114 * cb;
            textPaint.setColor(luminance > 140 ? 0xFF101318 : 0xFFFFFFFF);
            textPaint.setTextSize(r * 0.9f);
            float textY = cy - (textPaint.descent() + textPaint.ascent()) / 2f;
            canvas.drawText(LABELS[i], cx, textY, textPaint);
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (event.getAction() == MotionEvent.ACTION_DOWN) {
            return true;
        }
        if (event.getAction() == MotionEvent.ACTION_UP) {
            float x = event.getX();
            float y = event.getY();
            for (int i = 0; i < COUNT; i++) {
                float dx = x - centerX[i];
                float dy = y - centerY[i];
                float reach = radius[i] * 1.3f;
                if (dx * dx + dy * dy <= reach * reach) {
                    performClick();
                    if (listener != null) {
                        listener.onLedClick(i);
                    }
                    return true;
                }
            }
        }
        return super.onTouchEvent(event);
    }

    @Override
    public boolean performClick() {
        super.performClick();
        return true;
    }

    private float dp(float value) {
        return value * getResources().getDisplayMetrics().density;
    }
}
