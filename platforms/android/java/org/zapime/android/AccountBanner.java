// SPDX-License-Identifier: GPL-3.0-only
package org.zapime.android;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.View;

/** Compact branded keyboard illustration for the confirmed account screens. */
final class AccountBanner extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

    AccountBanner(Context context) {
        super(context);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    private void box(Canvas c, float x, float y, float w, float h, float radius, int color) {
        paint.setColor(color);
        paint.setStyle(Paint.Style.FILL);
        c.drawRoundRect(new RectF(x, y, x + w, y + h), radius, radius, paint);
    }

    private void text(Canvas c, String value, float x, float y, float size, int color, boolean bold) {
        paint.setColor(color);
        paint.setTextSize(size);
        paint.setTypeface(bold ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        c.drawText(value, x, y, paint);
    }

    private void key(Canvas c, int x, int y, int angle, String value) {
        c.save();
        c.rotate(angle, x + 15, y + 14);
        box(c, x, y + 4, 32, 31, 8, 0xff9dbbe6);
        box(c, x, y, 32, 31, 8, 0xfff7fbff);
        text(c, value, x + 8, y + 22, 16, 0xff1459db, true);
        c.restore();
    }

    @Override protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float scale = Math.min(getWidth() / 168f, getHeight() / 82f);
        canvas.save();
        canvas.translate((getWidth() - 168 * scale) / 2, (getHeight() - 82 * scale) / 2);
        canvas.scale(scale, scale);
        paint.setStyle(Paint.Style.STROKE);
        paint.setColor(0xffcadef6);
        paint.setStrokeWidth(0.8f);
        for (int i = 0; i < 5; i++)
            canvas.drawArc(new RectF(5 + i * 3, 20 + i * 3, 165 - i * 3, 120 - i * 3),
                    192, 155, false, paint);
        paint.setStyle(Paint.Style.FILL);
        key(canvas, 34, 25, -12, "中");
        key(canvas, 104, 25, 12, "A");
        canvas.save();
        canvas.rotate(-8, 84, 27);
        box(canvas, 64, 12, 44, 44, 10, 0xff1648b8);
        box(canvas, 64, 7, 44, 44, 10, 0xff216ff0);
        paint.setColor(Color.WHITE);
        Path bolt = new Path();
        bolt.moveTo(88, 12);
        bolt.lineTo(74, 31);
        bolt.lineTo(83, 31);
        bolt.lineTo(81, 46);
        bolt.lineTo(99, 25);
        bolt.lineTo(89, 25);
        bolt.close();
        canvas.drawPath(bolt, paint);
        canvas.restore();
        box(canvas, 16, 57, 142, 22, 6, 0xffbecfe8);
        box(canvas, 15, 54, 142, 22, 6, Color.WHITE);
        box(canvas, 18, 57, 41, 16, 4, 0xff155cde);
        text(canvas, "1 闪电", 22, 68, 9, Color.WHITE, true);
        text(canvas, "2 闪点", 64, 68, 9, 0xff142b51, false);
        text(canvas, "3 山巅", 106, 68, 9, 0xff142b51, false);
        canvas.restore();
    }
}
