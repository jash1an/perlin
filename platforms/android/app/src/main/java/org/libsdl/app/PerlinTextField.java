package org.libsdl.app;

import android.content.Context;
import android.text.Editable;
import android.text.Selection;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.widget.RelativeLayout;

// The invisible field that the screen keyboard writes into. SDL passes a backspace on to the game without removing
// the character here, so the keyboard corrected words of an old text and the game lost letters. In this package
// because SDL keeps its own field to itself.
public final class PerlinTextField extends SDLDummyEdit {
    private PerlinTextField(Context context) {
        super(context);
    }

    // SDL uses the field that is already there.
    public static void install(Context context) {
        if (SDLActivity.mTextEdit != null || SDLActivity.mLayout == null)
            return;
        PerlinTextField field = new PerlinTextField(context);
        field.setVisibility(View.GONE);
        SDLActivity.mLayout.addView(field, new RelativeLayout.LayoutParams(0, 0));
        SDLActivity.mTextEdit = field;
    }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo attributes) {
        super.onCreateInputConnection(attributes);
        ic = new Connection(this);
        return ic;
    }

    private static final class Connection extends SDLInputConnection {
        Connection(View field) {
            super(field, true);
        }

        @Override
        public boolean deleteSurroundingText(int before, int after) {
            Editable text = getEditable();
            if (before <= 0 || after != 0 || text == null)
                return super.deleteSurroundingText(before, after);
            int end = Math.min(Selection.getSelectionStart(text), Selection.getSelectionEnd(text));
            int composing = getComposingSpanStart(text);
            if (composing >= 0)
                end = Math.min(end, composing);
            int known = Math.min(before, Math.max(end, 0));
            if (known > 0) {
                text.delete(end - known, end);
                updateText();
            }
            // The game's field can hold more than was typed since the keyboard opened.
            for (int i = known; i < before; ++i)
                nativeGenerateScancodeForUnichar('\b');
            return true;
        }

        @Override
        public boolean deleteSurroundingTextInCodePoints(int before, int after) {
            Editable text = getEditable();
            if (before <= 0 || after != 0 || text == null)
                return super.deleteSurroundingTextInCodePoints(before, after);
            int end = Math.max(Math.min(Selection.getSelectionStart(text), Selection.getSelectionEnd(text)), 0);
            int points = Math.min(before, Character.codePointCount(text, 0, end));
            int units = end - Character.offsetByCodePoints(text, end, -points);
            return deleteSurroundingText(units + before - points, 0);
        }
    }
}
