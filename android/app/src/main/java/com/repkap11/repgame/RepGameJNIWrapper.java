package com.repkap11.repgame;

/**
 * Created by paul on 10/22/17.
 */

class RepGameJNIWrapper {
    static {
        // The bridge flavor's scene server must be loaded first: the
        // RepGame library calls rt4_scene_serve during init.
        if (BuildConfig.BRIDGE) {
            System.loadLibrary("rt4_scene");
        }
        System.loadLibrary("RepGameAndroid");
    }

    // Touch phases — must match TouchPhase in
    // include/common/touch_controls.hpp (TOUCH_DOWN..TOUCH_CANCEL).
    public static final int TOUCH_DOWN = 0;
    public static final int TOUCH_MOVE = 1;
    public static final int TOUCH_UP = 2;
    public static final int TOUCH_CANCEL = 3;

    // Returns false when the process already initialized the engine
    // once — the renderer must then restart the process (the engine is
    // init-once and cleanup() has already saved the world natively).
    // assets is used by the bridge flavor to open the bundled cache.
    public static native boolean onSurfaceCreated(String filesDir, android.content.res.AssetManager assets);

    public static native void onSurfaceDestroyed();

    public static native void onDrawFrame();

    public static native void onSizeChanged(int width, int height);

    // Forwarded MotionEvents — the shared C++ touch controls consume
    // these. Must be called on the GL thread (via queueEvent).
    public static native void touchEvent(int phase, long id, float x, float y);

    // Android back button → Input::backPressed (dismiss text capture or
    // search first, otherwise acts like Menu/Escape).
    public static native void backPressed();

    // Soft-keyboard bridge — mirrors repgame_wasm_wants_text /
    // repgame_wasm_text / repgame_wasm_text_key on the WASM build. The
    // renderer polls wantsText() once per frame; on an edge the activity
    // shows or hides the IME on the UI thread. The InputConnection feeds
    // committed text and editing keys back through text()/textKey() —
    // always on the GL thread via GLSurfaceView.queueEvent.
    public static native boolean wantsText();

    public static native void text(String utf8);

    // TEXT_KEY_BACKSPACE deletes before the cursor; TEXT_KEY_ENTER
    // submits the line (chat) / closes the field (search).
    public static native void textKey(int k);

    public static final int TEXT_KEY_BACKSPACE = 0;
    public static final int TEXT_KEY_ENTER = 1;

    public static native boolean shouldExit();

}
