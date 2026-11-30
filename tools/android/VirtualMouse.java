/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;

/** Relative touchpad input in surface coordinates. */
final class VirtualMouse {
    private final TouchInput.Sink sink;
    private final float slop, wheelStep;
    private Viewport viewport;
    private int width, height;
    private float x, y, startX, startY, lastX, lastY;
    private boolean active, twoFingers, moved;

    VirtualMouse(TouchInput.Sink sink, float slop, float wheelStep) {
        this.sink = sink;
        this.slop = slop;
        this.wheelStep = wheelStep;
    }

    void layout(Viewport next, int width, int height) {
        cancel();
        float rx = available() ? (x - viewport.x) / viewport.w : .5f;
        float ry = available() ? (y - viewport.y) / viewport.h : .5f;
        this.viewport = next;
        this.width = width;
        this.height = height;
        place(next.x + rx * next.w, next.y + ry * next.h);
    }

    boolean available() { return viewport != null && viewport.w > 0 && viewport.h > 0; }
    float x() { return x; }
    float y() { return y; }

    private void place(float x, float y) {
        this.x = Math.max(viewport.x, Math.min(x, Math.nextDown((float)viewport.x + viewport.w)));
        this.y = Math.max(viewport.y, Math.min(y, Math.nextDown((float)viewport.y + viewport.h)));
    }

    private void emit(int action, int button, float wheel) {
        sink.pointer(action, button, x, y, width, height, wheel);
    }

    void hover() { if(available()) emit(TouchInput.MOVE, 0, 0); }

    void down(float px, float py) {
        cancel();
        if(!available()) return;
        active = true;
        startX = lastX = px;
        startY = lastY = py;
    }

    void secondDown(float px, float py) {
        if(!active) return;
        twoFingers = true;
        startX = lastX = px;
        startY = lastY = py;
    }

    void move(float px, float py) {
        if(!active) return;
        if(!moved && Math.hypot(px - startX, py - startY) <= slop) return;
        moved = true;
        if(twoFingers) {
            int steps = (int)((py - lastY) / wheelStep);
            if(steps != 0) {
                lastY += steps * wheelStep;
                emit(TouchInput.WHEEL, 0, steps);
            }
        } else {
            float previousX = x, previousY = y;
            place(x + px - lastX, y + py - lastY);
            lastX = px;
            lastY = py;
            if(x != previousX || y != previousY) hover();
        }
    }

    void up(float px, float py) {
        if(!active) return;
        move(px, py);
        if(!moved) {
            int button = twoFingers ? 1 : 0;
            emit(TouchInput.DOWN, button, 0);
            emit(TouchInput.UP, button, 0);
        }
        cancel();
    }

    void cancel() { active = twoFingers = moved = false; }
}
