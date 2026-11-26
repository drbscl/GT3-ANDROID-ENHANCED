package org.gt3enhanced.android;

import static org.gt3enhanced.android.GameInput.*;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.MotionEvent;
import android.view.View;

/** Skate 3 Mobile-style arrangement, mapped to the game's DualShock controls. */
final class TouchPadView extends View {
    private static final int STICK = 0, DPAD = 1, CIRCLE_BUTTON = 2, PILL = 3;
    private static final int IDLE = 0x690c0c0f, PRESSED = 0xbeff701c, OUTLINE = 0xcdffffff;

    private static final class Target {
        final String text;
        final int shape, mask;
        final RectF bounds = new RectF();
        final float fx, fy, dx, dy, halfWidth, halfHeight;
        float cx, cy, vx, vy;
        int pointer = -1;

        Target(String text, int shape, int mask, float fx, float fy, float dx, float dy, float w, float h) {
            this.text = text;
            this.shape = shape;
            this.mask = mask;
            this.fx = fx;
            this.fy = fy;
            this.dx = dx;
            this.dy = dy;
            halfWidth = w;
            halfHeight = h;
        }

        void layout(int width, int height, float unit) {
            cx = fx * width + dx * unit;
            cy = fy * height + dy * unit;
            bounds.set(cx - halfWidth * unit, cy - halfHeight * unit, cx + halfWidth * unit, cy + halfHeight * unit);
        }

        boolean contains(float x, float y) {
            if (shape == DPAD || shape == PILL) return bounds.contains(x, y);
            float px = (x - cx) / bounds.width(), py = (y - cy) / bounds.height();
            return px * px + py * py <= .33f;
        }

        void move(float x, float y) {
            if (shape != STICK && shape != DPAD) return;
            float nx = (x - cx) / (bounds.width() * .5f), ny = (y - cy) / (bounds.height() * .5f);
            if (shape == STICK) {
                float radius = (float) Math.sqrt(nx * nx + ny * ny);
                float divisor = Math.max(1, radius);
                vx = radius < .08f ? 0 : nx / divisor;
                vy = radius < .08f ? 0 : ny / divisor;
            } else {
                vx = nx < -.20f ? -1 : nx > .20f ? 1 : 0;
                vy = ny < -.20f ? -1 : ny > .20f ? 1 : 0;
            }
        }

        void release() {
            pointer = -1;
            vx = vy = 0;
        }

        int buttons() {
            if (pointer < 0) return 0;
            if (shape != DPAD) return mask;
            return (vx < 0 ? LEFT : vx > 0 ? RIGHT : 0) | (vy < 0 ? UP : vy > 0 ? DOWN : 0);
        }
    }

    private final Target ls = round("L", STICK, 0, .16f, .73f, .78f);
    private final Target rs = round("R", STICK, 0, .67f, .77f, .78f);
    private final Target[] targets = {
        ls, rs, round("", DPAD, 0, .32f, .72f, .98f),
        face("×", CROSS, 0, .68f), face("○", CIRCLE, .68f, 0),
        face("□", SQUARE, -.68f, 0), face("△", TRIANGLE, 0, -.68f),
        pill("L2", L2, .07f, .10f, 1.25f, .55f), pill("L1", L1, .20f, .10f, 1.25f, .55f),
        pill("R1", R1, .80f, .10f, 1.25f, .55f), pill("R2", R2, .93f, .10f, 1.25f, .55f),
        pill("SELECT", SELECT, .44f, .79f, 1.35f, .52f), pill("START", START, .55f, .79f, 1.35f, .52f),
        round("L3", L3, .07f, .48f), round("R3", R3, .73f, .48f),
    };
    private final RectF toggle = new RectF();
    private final RectF scratch = new RectF();
    private final Paint shape = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final GameInput.Sink sink;
    private float unit, density;
    private boolean manualHidden;

    TouchPadView(Context context, GameInput.Sink sink) {
        super(context);
        this.sink = sink;
        density = getResources().getDisplayMetrics().density;
        text.setColor(0xffffffff);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.DEFAULT_BOLD);
    }

    private static Target round(String label, int shape, int mask, float x, float y, float r) {
        return new Target(label, shape, mask, x, y, 0, 0, r, r);
    }

    private static Target round(String label, int mask, float x, float y) {
        return round(label, CIRCLE_BUTTON, mask, x, y, .31f);
    }

    private static Target face(String label, int mask, float dx, float dy) {
        return new Target(label, CIRCLE_BUTTON, mask, .85f, .68f, dx, dy, .38f, .38f);
    }

    private static Target pill(String label, int mask, float x, float y, float width, float height) {
        return new Target(label, PILL, mask, x, y, 0, 0, width * .5f, height * .5f);
    }

    @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        if (clear()) publish();
        unit = Math.min(w / 16f, h / 9f);
        for (Target target : targets) target.layout(w, h, unit);
        float top = Math.max(18 * density, h * .035f);
        float badgeWidth = Math.max(48 * density, unit * 1.35f);
        toggle.set((w - badgeWidth) * .5f, top, (w + badgeWidth) * .5f, top + Math.max(23 * density, unit * .46f));
    }

    boolean clear() {
        boolean changed = false;
        for (Target target : targets) {
            changed |= target.pointer >= 0;
            target.release();
        }
        if (changed) invalidate();
        return changed;
    }

    @Override protected void onDraw(Canvas canvas) {
        rounded(canvas, toggle, 9 * density, 0xaf0f0f12, 0xdcff701c);
        label(canvas, manualHidden ? "TOUCH" : "HIDE", toggle.centerX(), toggle.centerY(), 11 * density);
        if (manualHidden) return;
        for (Target target : targets) {
            boolean held = target.pointer >= 0;
            int fill = held ? PRESSED : IDLE;
            float x = target.cx, y = target.cy, radius = target.bounds.width() * .5f;
            switch (target.shape) {
                case STICK:
                    circle(canvas, x, y, radius, IDLE);
                    float knobX = x + target.vx * radius * .58f, knobY = y + target.vy * radius * .58f;
                    circle(canvas, knobX, knobY, radius * .43f, fill);
                    label(canvas, target.text, knobX, knobY, radius * .34f);
                    break;
                case DPAD:
                    float arm = radius * .36f;
                    scratch.set(x - arm, y - radius, x + arm, y + radius);
                    rounded(canvas, scratch, 6 * density, fill, OUTLINE);
                    scratch.set(x - radius, y - arm, x + radius, y + arm);
                    rounded(canvas, scratch, 6 * density, fill, OUTLINE);
                    break;
                case PILL:
                    rounded(canvas, target.bounds, 10 * density, fill, OUTLINE);
                    label(canvas, target.text, x, y, Math.min(unit * .3f, 11 * density));
                    break;
                default:
                    circle(canvas, x, y, radius, fill);
                    label(canvas, target.text, x, y, radius * .76f);
                    break;
            }
        }
    }

    private void rounded(Canvas canvas, RectF rect, float radius, int fill, int stroke) {
        shape.setStyle(Paint.Style.FILL);
        shape.setColor(fill);
        canvas.drawRoundRect(rect, radius, radius, shape);
        shape.setStyle(Paint.Style.STROKE);
        shape.setStrokeWidth(density * 1.6f);
        shape.setColor(stroke);
        canvas.drawRoundRect(rect, radius, radius, shape);
    }

    private void circle(Canvas canvas, float x, float y, float radius, int fill) {
        shape.setStyle(Paint.Style.FILL);
        shape.setColor(fill);
        canvas.drawCircle(x, y, radius, shape);
        shape.setStyle(Paint.Style.STROKE);
        shape.setStrokeWidth(density * 1.6f);
        shape.setColor(OUTLINE);
        canvas.drawCircle(x, y, radius, shape);
    }

    private void label(Canvas canvas, String value, float x, float y, float size) {
        text.setTextSize(size);
        canvas.drawText(value, x, y - (text.ascent() + text.descent()) * .5f, text);
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        int index = event.getActionIndex();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                float x = event.getX(index), y = event.getY(index);
                if (toggle.contains(x, y)) {
                    manualHidden = !manualHidden;
                    clear();
                    publish();
                } else if (!manualHidden) {
                    for (int i = targets.length - 1; i >= 0; --i) {
                        Target target = targets[i];
                        if (target.pointer < 0 && target.contains(x, y)) {
                            target.pointer = event.getPointerId(index);
                            target.move(x, y);
                            publish();
                            break;
                        }
                    }
                }
                return true; // Track the gesture even if its first finger missed a control.
            case MotionEvent.ACTION_MOVE:
                boolean moved = false;
                for (Target target : targets) {
                    if (target.pointer < 0) continue;
                    int p = event.findPointerIndex(target.pointer);
                    if (p < 0) target.release();
                    else target.move(event.getX(p), event.getY(p));
                    moved = true;
                }
                if (moved) publish();
                return true;
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_UP:
                int pointer = event.getPointerId(index);
                for (Target target : targets) {
                    if (target.pointer == pointer) {
                        target.release();
                        publish();
                        break;
                    }
                }
                return true;
            case MotionEvent.ACTION_CANCEL:
                if (clear()) publish();
                return true;
            default:
                return false;
        }
    }

    private void publish() {
        int buttons = 0;
        for (Target target : targets) buttons |= target.buttons();
        int sticks = GameInput.stick(rs.vx) | GameInput.stick(rs.vy) << 8
                | GameInput.stick(ls.vx) << 16 | GameInput.stick(ls.vy) << 24;
        sink.submit(buttons, sticks, (buttons & L2) != 0 ? 255 : 0, (buttons & R2) != 0 ? 255 : 0, !manualHidden);
        invalidate();
    }
}
