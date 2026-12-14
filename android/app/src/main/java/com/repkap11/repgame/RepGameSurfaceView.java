package com.repkap11.repgame;

import android.content.Context;
import android.opengl.GLSurfaceView;
import android.text.InputType;
import android.util.AttributeSet;
import android.view.KeyEvent;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

/**
 * GLSurfaceView that can host the soft keyboard. While a native text
 * capture wants input (chat, sign edit, creative search) the activity
 * shows the IME on this view, and the InputConnection below forwards
 * committed text plus DEL/ENTER back through RepGameJNIWrapper — the
 * same text_chars/text_* counter feed SDL text events use on desktop.
 */
public class RepGameSurfaceView extends GLSurfaceView {

    public RepGameSurfaceView(Context context) {
        super(context);
        init();
    }

    public RepGameSurfaceView(Context context, AttributeSet attrs) {
        super(context, attrs);
        init();
    }

    private void init() {
        // The IME only binds an input connection to a focused view.
        setFocusable(true);
        setFocusableInTouchMode(true);
    }

    @Override
    public boolean onCheckIsTextEditor() {
        return true;
    }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo outAttrs) {
        // NO_SUGGESTIONS + VISIBLE_PASSWORD keep the IME committing plain
        // characters — no composing spans or autocorrect — matching the
        // printable-ASCII feed the native side expects. NO_FULLSCREEN
        // keeps the in-game chat box on screen (adjustPan lifts it above
        // the keyboard) instead of swapping in a fullscreen extract
        // field; DONE gives the IME a submit button wired to Enter.
        outAttrs.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
                | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD;
        outAttrs.imeOptions = EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        return new RepGameInputConnection(this);
    }

    /**
     * The IME's write channel into the game. fullEditor=false — there is
     * no editable text backing this, only the events matter. Callbacks
     * arrive on the UI thread; every native write is posted through
     * queueEvent so Input stays single-threaded on the GL thread, the
     * same rule the touch path follows.
     */
    private static class RepGameInputConnection extends BaseInputConnection {
        private final GLSurfaceView mView;

        RepGameInputConnection(GLSurfaceView view) {
            super(view, false);
            mView = view;
        }

        @Override
        public boolean commitText(CharSequence text, int newCursorPosition) {
            final String s = text.toString();
            mView.queueEvent(() -> RepGameJNIWrapper.text(s));
            return true;
        }

        @Override
        public boolean deleteSurroundingText(int beforeLength, int afterLength) {
            final int n = beforeLength;
            mView.queueEvent(() -> {
                for (int i = 0; i < n; i++) {
                    RepGameJNIWrapper.textKey(RepGameJNIWrapper.TEXT_KEY_BACKSPACE);
                }
            });
            return true;
        }

        @Override
        public boolean sendKeyEvent(KeyEvent event) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                if (event.getKeyCode() == KeyEvent.KEYCODE_DEL) {
                    mView.queueEvent(() -> RepGameJNIWrapper.textKey(RepGameJNIWrapper.TEXT_KEY_BACKSPACE));
                    return true;
                }
                if (event.getKeyCode() == KeyEvent.KEYCODE_ENTER) {
                    mView.queueEvent(() -> RepGameJNIWrapper.textKey(RepGameJNIWrapper.TEXT_KEY_ENTER));
                    return true;
                }
            }
            // Any other down key with a unicode arrives back here as
            // commitText — hardware keyboards work for free.
            return super.sendKeyEvent(event);
        }

        @Override
        public boolean performEditorAction(int editorAction) {
            // The IME's Done button submits the line like Enter.
            mView.queueEvent(() -> RepGameJNIWrapper.textKey(RepGameJNIWrapper.TEXT_KEY_ENTER));
            return true;
        }
    }
}
