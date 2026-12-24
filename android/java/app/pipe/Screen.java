package app.pipe;

import android.text.Editable;
import android.text.InputType;
import android.text.Selection;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.SurfaceView;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

/** The surface the host draws on, and where fingers, mouse and keyboard arrive. */
final class Screen extends SurfaceView {
    private static final int DOWN = 4, MOVE = 5, UP = 6, CANCEL = 7, WHEEL = 8;   // PIPE_EV_POINTER_*
    private static final int KEY_BACKSPACE = 8, KEY_ENTER = 13;
    boolean typing;             // only then is this a text field, or some systems open the keyboard on their own
    private Line line;
    private int button;

    Screen(Main m) {
        super(m);
        setFocusable(true);
        setFocusableInTouchMode(true);
        setDefaultFocusHighlightEnabled(false);
    }

    // ---- fingers and mouse ----
    @Override public boolean onTouchEvent(MotionEvent e) {
        boolean mouse = e.isFromSource(InputDevice.SOURCE_MOUSE);
        int i = e.getActionIndex();
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                requestUnbufferedDispatch(e);     // every position at once, not one batch per frame: the page sticks to the finger
                int b = e.getButtonState();
                button = !mouse ? 0 : (b & MotionEvent.BUTTON_SECONDARY) != 0 ? 2 : (b & MotionEvent.BUTTON_TERTIARY) != 0 ? 1 : 0;
                send(DOWN, e, i, mouse);
                break;
            case MotionEvent.ACTION_POINTER_DOWN: send(DOWN, e, i, mouse); break;
            case MotionEvent.ACTION_POINTER_UP: case MotionEvent.ACTION_UP: send(UP, e, i, mouse); break;
            case MotionEvent.ACTION_MOVE: for (int p = 0; p < e.getPointerCount(); p++) send(MOVE, e, p, mouse); break;
            case MotionEvent.ACTION_CANCEL: for (int p = 0; p < e.getPointerCount(); p++) send(CANCEL, e, p, mouse); break;
            default: return super.onTouchEvent(e);
        }
        return true;
    }
    private void send(int type, MotionEvent e, int i, boolean mouse) {
        Main.nPointer(type, e.getPointerId(i), type == MOVE ? 0 : button, !mouse, e.getX(i), e.getY(i), 0, 0);
    }
    @Override public boolean onHoverEvent(MotionEvent e) {
        if (e.getActionMasked() == MotionEvent.ACTION_HOVER_MOVE) send(MOVE, e, 0, true);
        return true;
    }
    @Override public boolean onGenericMotionEvent(MotionEvent e) {
        if (e.getActionMasked() == MotionEvent.ACTION_SCROLL && e.isFromSource(InputDevice.SOURCE_CLASS_POINTER)) {
            float step = 64 * getResources().getDisplayMetrics().density;
            Main.nPointer(WHEEL, 0, 0, false, e.getX(), e.getY(), e.getAxisValue(MotionEvent.AXIS_HSCROLL) * step,
                e.getAxisValue(MotionEvent.AXIS_VSCROLL) * step);
            return true;
        }
        return super.onGenericMotionEvent(e);   // joysticks: Android turns what nobody wants into arrow keys
    }

    // ---- the system keyboard ----
    @Override public boolean onCheckIsTextEditor() { return typing; }
    @Override public InputConnection onCreateInputConnection(EditorInfo o) {
        if (!typing) return null;
        o.inputType = InputType.TYPE_CLASS_TEXT;
        o.imeOptions = EditorInfo.IME_ACTION_SEARCH | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        o.initialSelStart = o.initialSelEnd = 0;
        return line = new Line();
    }
    /** The text field changed without the keyboard: start over with an empty line. */
    void forget() {
        if (line != null && line.sent.isEmpty() && typing) return;
        line = null;
        ((InputMethodManager) getContext().getSystemService(Main.INPUT_METHOD_SERVICE)).restartInput(this);
    }

    /**
     * What was typed since the keyboard opened. Keyboards rewrite: a word while it is being composed, a finished word
     * when correcting. So they edit this line as they like, and after each edit only the difference goes to the
     * core, which knows no more than "delete backwards" and "insert".
     */
    private final class Line extends BaseInputConnection {
        String sent = "";
        private int depth;

        Line() { super(Screen.this, true); }

        private boolean done(boolean ok) {
            if (depth > 0 || line != this) return ok;
            Editable t = getEditable();
            String now = t.toString();
            if (!now.equals(sent)) {
                Main.nType(sent, now);
                sent = now;
            }
            ((InputMethodManager) getContext().getSystemService(Main.INPUT_METHOD_SERVICE)).updateSelection(Screen.this,
                Selection.getSelectionStart(t), Selection.getSelectionEnd(t), getComposingSpanStart(t), getComposingSpanEnd(t));
            return ok;
        }
        // The base class wraps its own work in batches; only the outermost end counts.
        @Override public boolean beginBatchEdit() { depth++; return true; }
        @Override public boolean endBatchEdit() {
            if (depth > 0) depth--;
            done(true);
            return depth > 0;
        }
        @Override public boolean commitText(CharSequence t, int at) { 
            return "\n".contentEquals(t) ? enter() : done(super.commitText(t, at));
        }
        @Override public boolean setComposingText(CharSequence t, int at) { return done(super.setComposingText(t, at)); }
        @Override public boolean setComposingRegion(int a, int b) { return done(super.setComposingRegion(a, b)); }
        @Override public boolean finishComposingText() { return done(super.finishComposingText()); }
        @Override public boolean setSelection(int a, int b) { return done(super.setSelection(a, b)); }
        @Override public boolean deleteSurroundingText(int before, int after) {
            if (sent.isEmpty() && before > 0) {   // text from before the keyboard opened: only the core has it
                for (int i = 0; i < Math.min(before, 64); i++) Main.nTap(KEY_BACKSPACE);
                return true;
            }
            return done(super.deleteSurroundingText(before, after));
        }
        @Override public boolean deleteSurroundingTextInCodePoints(int before, int after) {
            return sent.isEmpty() ? deleteSurroundingText(before, after) : done(super.deleteSurroundingTextInCodePoints(before, after));
        }
        @Override public boolean performEditorAction(int action) { return enter(); }
        private boolean enter() {
            done(true);
            Main.nTap(KEY_ENTER);
            forget();
            return true;
        }
    }
}
