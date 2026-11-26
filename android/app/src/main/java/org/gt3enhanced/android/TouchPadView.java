package org.gt3enhanced.android;

import static org.gt3enhanced.android.GameInput.*;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.util.SparseIntArray;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

/** ARMSX2's landscape controls, limited to the buttons GT3 uses by default. */
final class TouchPadView extends View {
    private static final int STICK = 0, DPAD = 1, FACE = 2, SHOULDER = 3, SYSTEM = 4;
    private static final int IDLE = 0xa6434548, PRESSED = 0xdb777e85, OUTLINE = 0x7a151618;
    private static final int[] DIRECTIONS = {UP, RIGHT, DOWN, LEFT};

    private static final class Target {
        final String text;
        final int shape, mask;
        final RectF bounds = new RectF();
        final float fx, fy, halfWidth, halfHeight;
        float cx, cy, vx, vy;
        int pointer = -1;

        Target(String text, int shape, int mask, float fx, float fy, float w, float h) {
            this.text = text;
            this.shape = shape;
            this.mask = mask;
            this.fx = fx;
            this.fy = fy;
            halfWidth = w;
            halfHeight = h;
        }

        void layout(int width, int height, float unit) {
            cx = Math.max(halfWidth * unit, Math.min(width - halfWidth * unit, fx * width));
            cy = Math.max(halfHeight * unit, Math.min(height - halfHeight * unit, fy * height));
            bounds.set(cx - halfWidth * unit, cy - halfHeight * unit, cx + halfWidth * unit, cy + halfHeight * unit);
        }

        boolean contains(float x, float y) {
            if (shape == DPAD || shape == SYSTEM) return bounds.contains(x, y);
            // The shoulder press area extends above and below its short artwork.
            float px = (x - cx) / bounds.width(), py = (y - cy) / bounds.width();
            return px * px + py * py <= (slides() ? .62f * .62f : .25f);
        }

        boolean slides() { return shape == FACE || shape == SHOULDER; }

        void move(float x, float y) {
            if (shape != STICK && shape != DPAD) return;
            float nx = (x - cx) / (bounds.width() * .5f), ny = (y - cy) / (bounds.height() * .5f);
            if (shape == STICK) {
                float radius = (float) Math.sqrt(nx * nx + ny * ny);
                float divisor = Math.max(.66f, radius);
                vx = radius < .06f ? 0 : nx / divisor;
                vy = radius < .06f ? 0 : ny / divisor;
            } else {
                float ax = Math.abs(nx), ay = Math.abs(ny);
                boolean live = nx * nx + ny * ny >= .08f * .08f;
                vx = live && ax >= ay * .55f ? Math.signum(nx) : 0;
                vy = live && ay >= ax * .55f ? Math.signum(ny) : 0;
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

    private final Target ls = round(STICK, 0, .28f, .80f, 130);
    private final Target rs = round(STICK, 0, .72f, .80f, 130);
    private final Target[] targets = {
        ls, rs, round(DPAD, 0, .10f, .55f, 150),
        round(FACE, TRIANGLE, .86f, .45f, 58), round(FACE, SQUARE, .80f, .55f, 58),
        round(FACE, CIRCLE, .92f, .55f, 58), round(FACE, CROSS, .86f, .65f, 58),
        new Target("L2", SHOULDER, L2, .08f, .10f, 32, 16),
        new Target("L1", SHOULDER, L1, .08f, .23f, 32, 16),
        new Target("R2", SHOULDER, R2, .92f, .10f, 32, 16),
        new Target("R1", SHOULDER, R1, .92f, .23f, 32, 16),
        new Target("SELECT", SYSTEM, SELECT, .45f, .92f, 30, 12),
        new Target("START", SYSTEM, START, .55f, .92f, 30, 12),
    };
    private final SparseIntArray gliding = new SparseIntArray(8);
    private final Path arrow = new Path();
    private final Path symbol = new Path();
    private final Paint shape = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final GameInput.Sink sink;
    private float unit;
    private int heldButtons;

    TouchPadView(Context context, GameInput.Sink sink) {
        super(context);
        this.sink = sink;
        text.setColor(0xbddde0e5);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.DEFAULT_BOLD);
        arrow.moveTo(-.29f, -.97f);
        arrow.lineTo(.29f, -.97f);
        arrow.lineTo(.36f, -.88f);
        arrow.lineTo(.36f, -.57f);
        arrow.lineTo(0, -.28f);
        arrow.lineTo(-.36f, -.57f);
        arrow.lineTo(-.36f, -.88f);
        arrow.close();
    }

    private static Target round(int shape, int mask, float x, float y, float size) {
        return new Target("", shape, mask, x, y, size * .5f, size * .5f);
    }

    @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        if (clear()) publish();
        unit = Math.min(getResources().getDisplayMetrics().density, Math.min(w / 620f, h / 390f));
        for (Target target : targets) target.layout(w, h, unit);
    }

    boolean clear() {
        boolean changed = heldButtons != 0 || gliding.size() != 0;
        gliding.clear();
        heldButtons = 0;
        for (Target target : targets) {
            changed |= target.pointer >= 0;
            target.release();
        }
        if (changed) invalidate();
        return changed;
    }

    @Override protected void onDraw(Canvas canvas) {
        for (Target target : targets) {
            boolean held = target.shape == STICK ? target.pointer >= 0 : (heldButtons & target.mask) != 0;
            int fill = held ? PRESSED : IDLE;
            float x = target.cx, y = target.cy, radius = target.bounds.width() * .5f;
            switch (target.shape) {
                case STICK:
                    circle(canvas, x, y, radius, 0xa32a2c2e);
                    float knobX = x + target.vx * radius * .66f, knobY = y + target.vy * radius * .66f;
                    circle(canvas, knobX, knobY, radius * .40f, held ? PRESSED : 0xb64e5155);
                    break;
                case DPAD:
                    canvas.save();
                    canvas.translate(x, y);
                    canvas.scale(radius, radius);
                    for (int bit : DIRECTIONS) {
                        shape.setColor((heldButtons & bit) != 0 ? PRESSED : IDLE);
                        canvas.drawPath(arrow, shape);
                        canvas.rotate(90);
                    }
                    canvas.restore();
                    break;
                case SHOULDER:
                case SYSTEM:
                    rounded(canvas, target.bounds, 7 * unit, fill);
                    label(canvas, target.text, x, y, (target.shape == SYSTEM ? 12 : 16) * unit);
                    break;
                default:
                    circle(canvas, x, y, radius, fill);
                    drawFace(canvas, target.mask, x, y, radius);
                    break;
            }
        }
    }

    private void rounded(Canvas canvas, RectF rect, float radius, int fill) {
        shape.setStyle(Paint.Style.FILL);
        shape.setColor(fill);
        canvas.drawRoundRect(rect, radius, radius, shape);
        shape.setStyle(Paint.Style.STROKE);
        shape.setStrokeWidth(unit * 1.4f);
        shape.setColor(OUTLINE);
        canvas.drawRoundRect(rect, radius, radius, shape);
        shape.setStyle(Paint.Style.FILL);
    }

    private void circle(Canvas canvas, float x, float y, float radius, int fill) {
        shape.setStyle(Paint.Style.FILL);
        shape.setColor(fill);
        canvas.drawCircle(x, y, radius, shape);
        shape.setStyle(Paint.Style.STROKE);
        shape.setStrokeWidth(unit * 1.4f);
        shape.setColor(OUTLINE);
        canvas.drawCircle(x, y, radius, shape);
        shape.setStyle(Paint.Style.FILL);
    }

    private void label(Canvas canvas, String value, float x, float y, float size) {
        text.setTextSize(size);
        canvas.drawText(value, x, y - (text.ascent() + text.descent()) * .5f, text);
    }

    private void drawFace(Canvas canvas, int button, float x, float y, float radius) {
        shape.setStyle(Paint.Style.STROKE);
        shape.setStrokeWidth(radius * .11f);
        float s = radius * .48f;
        switch (button) {
            case CROSS:
                shape.setColor(0xd19bafd6);
                canvas.drawLine(x - s, y - s, x + s, y + s, shape);
                canvas.drawLine(x + s, y - s, x - s, y + s, shape);
                break;
            case CIRCLE:
                shape.setColor(0xcec47a7b);
                canvas.drawCircle(x, y, s, shape);
                break;
            case SQUARE:
                shape.setColor(0xcea98cae);
                canvas.drawRect(x - s, y - s, x + s, y + s, shape);
                break;
            default:
                shape.setColor(0xce7db7a6);
                symbol.rewind();
                symbol.moveTo(x, y - s * 1.15f);
                symbol.lineTo(x + s, y + s * .8f);
                symbol.lineTo(x - s, y + s * .8f);
                symbol.close();
                canvas.drawPath(symbol, shape);
                break;
        }
        shape.setStyle(Paint.Style.FILL);
    }

    private int glideAt(float x, float y) {
        int bits = 0;
        for (Target target : targets)
            if (target.slides() && target.contains(x, y)) bits |= target.mask;
        return bits;
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        int index = event.getActionIndex();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                float x = event.getX(index), y = event.getY(index);
                int id = event.getPointerId(index);
                int bits = glideAt(x, y);
                if (bits != 0) {
                    gliding.put(id, bits);
                    publish();
                    return true;
                }
                for (Target target : targets) {
                    if (!target.slides() && target.pointer < 0 && target.contains(x, y)) {
                        target.pointer = id;
                        target.move(x, y);
                        publish();
                        break;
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
                for (int i = gliding.size() - 1; i >= 0; --i) {
                    int p = event.findPointerIndex(gliding.keyAt(i));
                    if (p < 0) gliding.removeAt(i);
                    else gliding.put(gliding.keyAt(i), glideAt(event.getX(p), event.getY(p)));
                    moved = true;
                }
                if (moved) publish();
                return true;
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_UP:
                int pointer = event.getPointerId(index);
                int slide = gliding.indexOfKey(pointer);
                if (slide >= 0) {
                    gliding.removeAt(slide);
                    publish();
                    return true;
                }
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
        for (int i = 0; i < gliding.size(); ++i) buttons |= gliding.valueAt(i);
        if ((buttons & ~heldButtons) != 0) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
        heldButtons = buttons;
        int sticks = GameInput.stick(rs.vx) | GameInput.stick(rs.vy) << 8
                | GameInput.stick(ls.vx) << 16 | GameInput.stick(ls.vy) << 24;
        sink.submit(buttons, sticks, (buttons & L2) != 0 ? 255 : 0, (buttons & R2) != 0 ? 255 : 0, true);
        invalidate();
    }
}
