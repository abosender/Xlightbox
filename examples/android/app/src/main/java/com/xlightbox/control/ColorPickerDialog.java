package com.xlightbox.control;

import android.app.Dialog;
import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.view.Gravity;
import android.view.LayoutInflater;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.TextView;

import com.github.antonpopoff.colorwheel.ColorWheel;

import java.util.Locale;

/**
 * Hue-ring color picker using the AntonPopoff android-color-wheel library
 * (com.github.antonpopoff:colorwheel, MIT). The wheel is HSV with value fixed at
 * 1, so it returns vivid colors; overall dimming stays on the device brightness.
 */
public final class ColorPickerDialog {

    public interface OnColorPicked {
        void onColor(int color);
    }

    private ColorPickerDialog() {
    }

    public static Dialog show(Context context, int initialColor, OnColorPicked listener) {
        Dialog dialog = new Dialog(context);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);

        View view = LayoutInflater.from(context).inflate(R.layout.dialog_color_picker, null);
        ColorWheel wheel = view.findViewById(R.id.colorWheel);
        TextView hexText = view.findViewById(R.id.hexText);

        wheel.setRgb(initialColor);
        hexText.setText(formatHex(initialColor));

        // Keep the hex label in sync while dragging. Returning false lets the
        // wheel continue to handle the touch itself.
        wheel.setOnTouchListener((v, event) -> {
            v.post(() -> hexText.setText(formatHex(wheel.getRgb())));
            return false;
        });

        view.findViewById(R.id.cancelButton).setOnClickListener(v -> dialog.dismiss());
        view.findViewById(R.id.applyButton).setOnClickListener(v -> {
            listener.onColor(wheel.getRgb());
            dialog.dismiss();
        });

        dialog.setContentView(view);

        Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.setLayout(dp(context, 420), dp(context, 440));
            window.setGravity(Gravity.CENTER);
            window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            WindowManager.LayoutParams attrs = window.getAttributes();
            attrs.dimAmount = 0.6f;
            window.setAttributes(attrs);
        }

        dialog.show();
        return dialog;
    }

    private static String formatHex(int color) {
        return String.format(Locale.US, "#%06X", 0xFFFFFF & color);
    }

    private static int dp(Context context, int value) {
        return Math.round(value * context.getResources().getDisplayMetrics().density);
    }
}
