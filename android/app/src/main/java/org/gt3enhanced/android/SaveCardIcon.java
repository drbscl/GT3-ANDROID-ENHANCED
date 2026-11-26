package org.gt3enhanced.android;

import android.graphics.Bitmap;

import java.nio.BufferUnderflowException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;

/** Bounded still renderer of the PS2 icon format used by src/launcher/ps2_icon.cpp. */
final class SaveCardIcon {
    private static final int SIZE = 96, TEXTURE = 128;
    private static final int X = 0, Y = 1, Z = 2, R = 3, G = 4, B = 5, U = 6, V = 7, STRIDE = 8;

    static Bitmap render(byte[] model, byte[] iconSystem) {
        try {
            ByteBuffer in = ByteBuffer.wrap(model).order(ByteOrder.LITTLE_ENDIAN);
            if (in.getInt() != 0x10000) return null;
            int shapes = in.getInt();
            int maxTriangles = switch (shapes) {
                case 1 -> 600;
                case 2 -> 550;
                case 4 -> 500;
                case 6 -> 450;
                case 8 -> 400;
                default -> 0;
            };
            int textureType = in.getInt();
            in.getInt();
            int count = in.getInt();
            if (count < 3 || count % 3 != 0 || count / 3 > maxTriangles) return null;
            int start = in.position();
            in.position(start + count * (shapes * 8 + 16));
            float[] weights = readWeights(in, shapes);
            if (weights == null) return null;
            short[] texture = (textureType & 4) == 0 ? null : readTexture(in, (textureType & 8) != 0);
            if ((textureType & 4) != 0 && texture == null) return null;
            in.position(start);
            float[] lights = lights(iconSystem);
            float[] vertices = new float[count * STRIDE];
            for (int i = 0; i < vertices.length; i += STRIDE) {
                float x = 0, y = 0, z = 0;
                for (int s = 0; s < shapes; s++) {
                    x += weights[s] * in.getShort();
                    y += weights[s] * in.getShort();
                    z += weights[s] * in.getShort();
                    in.getShort();
                }
                float nx = in.getShort() / 4096f, ny = in.getShort() / 4096f, nz = in.getShort() / 4096f;
                in.getShort();
                vertices[i + U] = in.getShort() * (TEXTURE / 4096f);
                vertices[i + V] = in.getShort() * (TEXTURE / 4096f);
                int color = in.getInt();
                vertices[i + R] = color & 255;
                vertices[i + G] = (color >>> 8) & 255;
                vertices[i + B] = (color >>> 16) & 255;
                if (lights != null) {
                    float red = lights[18], green = lights[19], blue = lights[20];
                    for (int l = 0; l < 18; l += 6) {
                        float facing = -(lights[l] * nx + lights[l + 1] * ny + lights[l + 2] * nz);
                        if (facing > 0) {
                            red += facing * lights[l + 3];
                            green += facing * lights[l + 4];
                            blue += facing * lights[l + 5];
                        }
                    }
                    vertices[i + R] = clampColor(red * vertices[i + R]);
                    vertices[i + G] = clampColor(green * vertices[i + G]);
                    vertices[i + B] = clampColor(blue * vertices[i + B]);
                }
                float depth = Math.max(0.01f, z / 1024f + 50);
                float projection = 50f / (11f * depth);
                vertices[i + X] = (x / 1024f * projection + 1) * SIZE / 2;
                vertices[i + Y] = (1 + (y / 1024f + 10) * projection) * SIZE / 2;
                vertices[i + Z] = depth;
            }
            return rasterize(vertices, texture);
        } catch (BufferUnderflowException | IllegalArgumentException malformed) {
            return null;
        }
    }

    private static float[] readWeights(ByteBuffer in, int shapes) {
        int animations = in.getInt();
        if (animations < 1 || animations > 256) return null;
        float[] weights = new float[shapes];
        for (int a = 0; a < animations; a++) {
            long length = in.getInt() & 0xffffffffL;
            in.getFloat(); // Speed is unused at animation time zero.
            int offset = in.getInt();
            float time = length > 0 ? offset % length : offset;
            int frames = in.getInt();
            if (frames < 0 || frames > 8) return null;
            float sum = 0;
            for (int f = 0; f < frames; f++) {
                int shape = in.getInt(), keys = in.getInt();
                if (keys < 0 || keys > 10) return null;
                float value = 1, lastTime = 0, lastValue = 1;
                boolean selected = false;
                for (int k = 0; k < keys; k++) {
                    float at = in.getFloat(), next = in.getFloat();
                    if (!Float.isFinite(at) || !Float.isFinite(next)) return null;
                    if (a == 0 && !selected && time < at) {
                        float t = k == 0 ? 1 : (time - lastTime) / (at - lastTime);
                        value = lastValue * (1 - t) + next * t;
                        selected = true;
                    }
                    lastTime = at;
                    lastValue = next;
                }
                if (a == 0) {
                    if (!selected) value = lastValue;
                    if (shape >= 0 && shape < shapes) weights[shape] = value;
                    sum += value;
                }
            }
            if (a == 0) {
                if (sum <= 0 || !Float.isFinite(sum) || shapes == 1) {
                    Arrays.fill(weights, 0);
                    weights[0] = 1;
                } else {
                    for (int s = 0; s < shapes; s++) weights[s] /= sum;
                }
            }
        }
        return weights;
    }

    private static short[] readTexture(ByteBuffer in, boolean compressed) {
        short[] pixels = new short[TEXTURE * TEXTURE];
        if (!compressed) {
            for (int i = 0; i < pixels.length; i++) pixels[i] = in.getShort();
            return pixels;
        }
        int bytes = in.getInt();
        if (bytes < 0 || bytes > 0x10004 || bytes > in.remaining()) return null;
        int end = in.position() + (bytes & ~1);
        int i = 0;
        while (i < pixels.length && in.position() < end) {
            int count = in.getShort();
            if (count > 0 && in.position() < end && count <= pixels.length - i) {
                Arrays.fill(pixels, i, i + count, in.getShort());
                i += count;
            } else if (count < 0 && -count <= pixels.length - i && -count <= (end - in.position()) / 2) {
                for (int n = -count; n > 0; n--) pixels[i++] = in.getShort();
            } else if (count != 0) {
                return null;
            }
        }
        return i == pixels.length ? pixels : null;
    }

    private static float[] lights(byte[] icon) {
        if (icon.length < 0xc0) return null;
        ByteBuffer in = ByteBuffer.wrap(icon).order(ByteOrder.LITTLE_ENDIAN);
        float[] result = new float[21];
        for (int l = 0; l < 3; l++) {
            int dir = 0x50 + l * 16, color = 0x80 + l * 16, o = l * 6;
            float x = in.getFloat(dir), y = in.getFloat(dir + 4), z = in.getFloat(dir + 8);
            float len = (float) Math.sqrt(x * x + y * y + z * z);
            if (!Float.isFinite(len)) return null;
            if (len > 0) {
                result[o] = x / len;
                result[o + 1] = y / len;
                result[o + 2] = z / len;
            }
            for (int c = 0; c < 3; c++) result[o + c + 3] = in.getFloat(color + c * 4);
        }
        for (int c = 0; c < 3; c++) result[18 + c] = in.getFloat(0xb0 + c * 4);
        for (float value : result) if (!Float.isFinite(value)) return null;
        return result;
    }

    private static Bitmap rasterize(float[] p, short[] texture) {
        int[] pixels = new int[SIZE * SIZE];
        float[] depths = new float[pixels.length];
        Arrays.fill(depths, Float.POSITIVE_INFINITY);
        boolean drawn = false;
        for (int a = 0; a < p.length; a += STRIDE * 3) {
            int b = a + STRIDE, c = b + STRIDE;
            float ax = p[a + X], ay = p[a + Y], bx = p[b + X], by = p[b + Y], cx = p[c + X], cy = p[c + Y];
            float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
            if (!Float.isFinite(area) || Math.abs(area) < 1e-6f) continue;
            int x0 = Math.max(0, (int) Math.floor(Math.min(ax, Math.min(bx, cx))));
            int x1 = Math.min(SIZE - 1, (int) Math.ceil(Math.max(ax, Math.max(bx, cx))));
            int y0 = Math.max(0, (int) Math.floor(Math.min(ay, Math.min(by, cy))));
            int y1 = Math.min(SIZE - 1, (int) Math.ceil(Math.max(ay, Math.max(by, cy))));
            for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
                float px = x + 0.5f, py = y + 0.5f;
                float w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) / area;
                float w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) / area;
                float w2 = 1 - w0 - w1;
                if (!(w0 >= 0 && w1 >= 0 && w2 >= 0)) continue;
                float depth = blend(p, a, b, c, Z, w0, w1, w2);
                int i = y * SIZE + x;
                if (!(depth < depths[i])) continue;
                depths[i] = depth;
                float red = blend(p, a, b, c, R, w0, w1, w2);
                float green = blend(p, a, b, c, G, w0, w1, w2);
                float blue = blend(p, a, b, c, B, w0, w1, w2);
                if (texture != null) {
                    int u = texel(blend(p, a, b, c, U, w0, w1, w2));
                    int v = texel(blend(p, a, b, c, V, w0, w1, w2));
                    int rgb = texture[v * TEXTURE + u];
                    red *= (rgb & 31) / 16f;
                    green *= ((rgb >>> 5) & 31) / 16f;
                    blue *= ((rgb >>> 10) & 31) / 16f;
                }
                pixels[i] = 0xff000000 | (int) clampColor(red) << 16 | (int) clampColor(green) << 8 | (int) clampColor(blue);
                drawn = true;
            }
        }
        return drawn ? Bitmap.createBitmap(pixels, SIZE, SIZE, Bitmap.Config.ARGB_8888) : null;
    }

    private static float blend(float[] p, int a, int b, int c, int part, float w0, float w1, float w2) {
        return p[a + part] * w0 + p[b + part] * w1 + p[c + part] * w2;
    }

    private static float clampColor(float v) { return Math.min(255, Math.max(0, v)); }

    private static int texel(float p) { return Math.min(TEXTURE - 1, Math.max(0, (int) Math.floor(p))); }

    private SaveCardIcon() {}
}
