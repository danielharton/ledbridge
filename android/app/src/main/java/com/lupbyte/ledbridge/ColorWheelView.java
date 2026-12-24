package com.lupbyte.ledbridge;

import android.content.Context;
import android.graphics.*;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.View;

/** Hue around the circle, saturation from the center. Brightness has its own slider. */
public final class ColorWheelView extends View {
    interface Listener {
        void picked(int rgb);
    }
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final Paint ring = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final float density = getResources().getDisplayMetrics().density;
    private final float[] hsv = {0, 0, 1};
    private Listener listener;
    private Shader hue, saturation;
    private float cx, cy, radius;
    private boolean dragging;

    public ColorWheelView(Context context, AttributeSet attributes) {
        super(context, attributes);
        ring.setStyle(Paint.Style.STROKE);
    }
    void setListener(Listener l) { listener = l; }
    boolean dragging() { return dragging; }
    void setColor(int rgb) {
        Color.colorToHSV(rgb | 0xff000000, hsv);
        hsv[2] = 1;
        invalidate();
    }

    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec);
        int size = Math.min(width, Math.round(280 * density));
        setMeasuredDimension(width, size);
    }
    @Override
    protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        // Whole pixels, or the gradient's 0/360 degree seam shows as a thin line.
        cx = w / 2;
        cy = h / 2;
        radius = Math.min(cx, cy) - 14 * density;
        if (radius <= 0)
            return;
        int[] hues = new int[7];
        for (int i = 0; i < 7; i++)
            hues[i] = Color.HSVToColor(new float[] {(i * 60) % 360, 1, 1});
        // Two layers, because Android 7 draws a ComposeShader of these as plain white.
        hue = new SweepGradient(cx, cy, hues, null);
        saturation =
            new RadialGradient(cx, cy, radius, Color.WHITE, 0x00ffffff, Shader.TileMode.CLAMP);
    }
    @Override
    protected void onDraw(Canvas canvas) {
        if (radius <= 0)
            return;
        paint.setColor(Color.BLACK); // Only its full opacity matters here.
        paint.setShader(hue);
        canvas.drawCircle(cx, cy, radius, paint);
        paint.setShader(saturation);
        canvas.drawCircle(cx, cy, radius, paint);
        double angle = Math.toRadians(hsv[0]);
        float x = cx + (float)Math.cos(angle) * hsv[1] * radius;
        float y = cy + (float)Math.sin(angle) * hsv[1] * radius;
        paint.setShader(null);
        paint.setColor(Color.HSVToColor(hsv));
        canvas.drawCircle(x, y, 11 * density, paint);
        ring.setStrokeWidth(4 * density);
        ring.setColor(0x66000000);
        canvas.drawCircle(x, y, 11 * density, ring);
        ring.setStrokeWidth(2.5f * density);
        ring.setColor(Color.WHITE);
        canvas.drawCircle(x, y, 11 * density, ring);
    }
    @Override
    public boolean onTouchEvent(MotionEvent e) {
        float dx = e.getX() - cx, dy = e.getY() - cy;
        float distance = (float)Math.hypot(dx, dy);
        switch (e.getActionMasked()) {
        case MotionEvent.ACTION_DOWN:
            if (!isEnabled() || distance > radius + 14 * density)
                return false;
            dragging = true;
            getParent().requestDisallowInterceptTouchEvent(true);
            break;
        case MotionEvent.ACTION_UP:
            performClick();
            dragging = false;
            break;
        case MotionEvent.ACTION_CANCEL:
            dragging = false;
            return true;
        }
        hsv[0] = (float)((Math.toDegrees(Math.atan2(dy, dx)) + 360) % 360);
        hsv[1] = Math.min(1, distance / radius);
        invalidate();
        if (listener != null)
            listener.picked(Color.HSVToColor(hsv) & 0xffffff);
        return true;
    }
    @Override
    public boolean performClick() {
        return super.performClick();
    }
}
