package org.ariamist.app;

import android.content.res.Configuration;
import android.graphics.Outline;
import android.os.Bundle;
import android.view.View;
import android.view.ViewOutlineProvider;

import org.huxerui.HuxerUIActivity;

public final class MainActivity extends HuxerUIActivity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        View content = findViewById(android.R.id.content);
        // Keep the interior opaque until the first HuxerUI frame. Only the corners expose the host.
        int night = getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK;
        content.setBackgroundResource(night == Configuration.UI_MODE_NIGHT_YES
                ? android.R.color.background_dark : android.R.color.background_light);
        content.setOutlineProvider(new ViewOutlineProvider() {
            @Override
            public void getOutline(View view, Outline outline) {
                float radius = 22 * view.getResources().getDisplayMetrics().density;
                outline.setRoundRect(0, 0, view.getWidth(), view.getHeight(), radius);
                outline.setAlpha(0f);
            }
        });
        content.setClipToOutline(true);
    }
}
