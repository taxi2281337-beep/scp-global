package com.scpglobal.overlay.ui;

import android.content.Context;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.os.Build;
import android.text.InputType;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.scpglobal.overlay.domain.ChatMessage;
import com.scpglobal.overlay.domain.ServerStatus;

import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

public final class OverlayViewController {
    public interface Listener {
        void onSendRequested(String text, boolean radioMode);
        void onProximityToggled(boolean enabled);
    }

    private static final int MAX_VISIBLE_MESSAGES = 55;

    private final Context ctx;
    private final WindowManager wm;
    private final Listener listener;

    private LinearLayout pillView;
    private TextView pillLabel;
    private WindowManager.LayoutParams pillParams;

    private LinearLayout panelView;
    private WindowManager.LayoutParams panelParams;
    private TextView headerStatusView;
    private TextView modeToggleBtn;
    private TextView proxToggleBtn;
    private ScrollView msgScroll;
    private LinearLayout msgContainer;
    private EditText inputEdit;

    private boolean panelExpanded = false;
    private boolean inputFocused = false;
    private boolean radioMode = false;
    private boolean proximityEnabled;
    private int unreadCount = 0;
    private ServerStatus lastStatus = ServerStatus.offline();
    private String currentUsername = "";

    public OverlayViewController(Context ctx, WindowManager wm, boolean initialProximity, Listener listener) {
        this.ctx = ctx;
        this.wm = wm;
        this.proximityEnabled = initialProximity;
        this.listener = listener;
    }

    public void attach() {
        createPillView();
        createPanelView();
        addSystemMessage("SCP Global готов. Нажми на поле снизу, чтобы писать.");
    }

    public void detach() {
        try {
            if (pillView != null) wm.removeView(pillView);
        } catch (Exception ignored) {
        }
        try {
            if (panelView != null) wm.removeView(panelView);
        } catch (Exception ignored) {
        }
        pillView = null;
        panelView = null;
    }

    public void togglePanel() {
        setPanelExpanded(!panelExpanded);
    }

    public void setPanelExpanded(boolean expand) {
        panelExpanded = expand;
        if (pillView == null || panelView == null) return;
        if (expand) {
            unreadCount = 0;
            refreshPill();
            pillView.setVisibility(View.GONE);
            panelView.setVisibility(View.VISIBLE);
            scrollToBottom();
        } else {
            setInputFocus(false);
            panelView.setVisibility(View.GONE);
            pillView.setVisibility(View.VISIBLE);
        }
    }

    public void updateServerStatus(ServerStatus status, String username) {
        this.lastStatus = status != null ? status : ServerStatus.offline();
        this.currentUsername = username != null ? username : "";
        refreshHeader();
        refreshPill();
    }

    public void addSystemMessage(String text) {
        if (msgContainer == null) return;
        TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextColor(ThemeColors.TEXT_MUTED);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        tv.setPadding(UiStyle.dp(ctx, 4), UiStyle.dp(ctx, 2), UiStyle.dp(ctx, 4), UiStyle.dp(ctx, 2));
        msgContainer.addView(tv);
        trimMessages();
        scrollToBottom();
    }

    public void appendChatMessage(ChatMessage m) {
        if (msgContainer == null || m == null) return;

        SimpleDateFormat sdf = new SimpleDateFormat("HH:mm", Locale.getDefault());
        String timeStr = sdf.format(new Date(m.serverTime > 0 ? m.serverTime * 1000L : System.currentTimeMillis()));

        SpannableStringBuilder sb = new SpannableStringBuilder();
        int start = 0;
        sb.append("[").append(timeStr).append("] ");
        sb.setSpan(new ForegroundColorSpan(ThemeColors.TEXT_HINT), start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);

        if (m.isRadio()) {
            start = sb.length();
            sb.append("[РАЦИЯ] ");
            sb.setSpan(new ForegroundColorSpan(ThemeColors.ACCENT_RADIO), start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            sb.setSpan(new StyleSpan(Typeface.BOLD), start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        } else if (m.isRobloxChat()) {
            start = sb.length();
            sb.append("[RB] ");
            sb.setSpan(new ForegroundColorSpan(ThemeColors.ACCENT_ROBLOX), start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        }

        start = sb.length();
        sb.append(m.senderName).append(": ");
        int nameCol = m.isRadio() ? ThemeColors.ACCENT_RADIO_NAME : ThemeColors.ACCENT_GREEN;
        sb.setSpan(new ForegroundColorSpan(nameCol), start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        sb.setSpan(new StyleSpan(Typeface.BOLD), start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);

        start = sb.length();
        sb.append(m.text);
        sb.setSpan(new ForegroundColorSpan(ThemeColors.TEXT_PRIMARY), start, sb.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);

        TextView tv = new TextView(ctx);
        tv.setText(sb);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        tv.setPadding(UiStyle.dp(ctx, 4), UiStyle.dp(ctx, 2), UiStyle.dp(ctx, 4), UiStyle.dp(ctx, 2));
        msgContainer.addView(tv);
        trimMessages();

        if (!panelExpanded) {
            unreadCount++;
            refreshPill();
        } else {
            scrollToBottom();
        }
    }

    private int overlayWindowType() {
        return (Build.VERSION.SDK_INT >= 26)
            ? WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
            : WindowManager.LayoutParams.TYPE_PHONE;
    }

    private void createPillView() {
        pillView = new LinearLayout(ctx);
        pillView.setOrientation(LinearLayout.HORIZONTAL);
        pillView.setGravity(Gravity.CENTER);
        pillView.setPadding(UiStyle.dp(ctx, 12), UiStyle.dp(ctx, 8), UiStyle.dp(ctx, 12), UiStyle.dp(ctx, 8));
        pillView.setBackground(UiStyle.roundBg(ctx, ThemeColors.BG_PILL, ThemeColors.ACCENT_GREEN, 1.5f, 20f));

        pillLabel = new TextView(ctx);
        pillLabel.setText("SCP • ЧАТ");
        pillLabel.setTextColor(ThemeColors.TEXT_PRIMARY);
        pillLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        pillLabel.setTypeface(Typeface.DEFAULT_BOLD);
        pillView.addView(pillLabel);

        pillParams = new WindowManager.LayoutParams(
            WindowManager.LayoutParams.WRAP_CONTENT,
            WindowManager.LayoutParams.WRAP_CONTENT,
            overlayWindowType(),
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
            PixelFormat.TRANSLUCENT
        );
        pillParams.gravity = Gravity.TOP | Gravity.START;
        pillParams.x = UiStyle.dp(ctx, 16);
        pillParams.y = UiStyle.dp(ctx, 90);

        pillView.setOnTouchListener(new View.OnTouchListener() {
            private int startX, startY;
            private float touchX, touchY;
            private boolean moved;

            @Override
            public boolean onTouch(View v, MotionEvent e) {
                switch (e.getAction()) {
                    case MotionEvent.ACTION_DOWN:
                        startX = pillParams.x;
                        startY = pillParams.y;
                        touchX = e.getRawX();
                        touchY = e.getRawY();
                        moved = false;
                        return true;
                    case MotionEvent.ACTION_MOVE:
                        int dx = Math.round(e.getRawX() - touchX);
                        int dy = Math.round(e.getRawY() - touchY);
                        if (Math.abs(dx) > 8 || Math.abs(dy) > 8) moved = true;
                        pillParams.x = startX + dx;
                        pillParams.y = startY + dy;
                        wm.updateViewLayout(pillView, pillParams);
                        return true;
                    case MotionEvent.ACTION_UP:
                        if (!moved) setPanelExpanded(true);
                        return true;
                }
                return false;
            }
        });

        wm.addView(pillView, pillParams);
    }

    private void createPanelView() {
        panelView = new LinearLayout(ctx);
        panelView.setOrientation(LinearLayout.VERTICAL);
        panelView.setBackground(UiStyle.roundBg(ctx, ThemeColors.BG_PANEL, ThemeColors.BORDER_DEFAULT, 1.2f, 12f));
        int pad = UiStyle.dp(ctx, 8);
        panelView.setPadding(pad, pad, pad, pad);

        LinearLayout header = new LinearLayout(ctx);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        header.setPadding(UiStyle.dp(ctx, 4), UiStyle.dp(ctx, 2), UiStyle.dp(ctx, 4), UiStyle.dp(ctx, 6));

        headerStatusView = new TextView(ctx);
        headerStatusView.setText("SCP GLOBAL • Подключение...");
        headerStatusView.setTextColor(ThemeColors.TEXT_MUTED);
        headerStatusView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        headerStatusView.setTypeface(Typeface.DEFAULT_BOLD);
        header.addView(headerStatusView, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        LinearLayout.LayoutParams chipLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        );
        chipLp.setMargins(UiStyle.dp(ctx, 4), 0, 0, 0);

        proxToggleBtn = makeChip(proximityEnabled ? "25м" : "ВСЕ", proximityEnabled ? ThemeColors.BG_CHIP_ACTIVE : ThemeColors.BG_CHIP, ThemeColors.TEXT_SECONDARY);
        proxToggleBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                proximityEnabled = !proximityEnabled;
                proxToggleBtn.setText(proximityEnabled ? "25м" : "ВСЕ");
                proxToggleBtn.setBackground(UiStyle.roundBg(ctx, proximityEnabled ? ThemeColors.BG_CHIP_ACTIVE : ThemeColors.BG_CHIP, ThemeColors.BORDER_SUBTLE, 1f, 6f));
                if (listener != null) listener.onProximityToggled(proximityEnabled);
            }
        });
        header.addView(proxToggleBtn, chipLp);

        TextView minBtn = makeChip("—", ThemeColors.BG_CHIP, ThemeColors.TEXT_PRIMARY);
        minBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setPanelExpanded(false);
            }
        });
        header.addView(minBtn, chipLp);
        panelView.addView(header);

        msgScroll = new ScrollView(ctx);
        msgScroll.setVerticalScrollBarEnabled(true);
        msgContainer = new LinearLayout(ctx);
        msgContainer.setOrientation(LinearLayout.VERTICAL);
        msgScroll.addView(msgContainer);

        LinearLayout.LayoutParams scrollLp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            UiStyle.dp(ctx, 165)
        );
        scrollLp.setMargins(0, UiStyle.dp(ctx, 2), 0, UiStyle.dp(ctx, 6));
        panelView.addView(msgScroll, scrollLp);

        LinearLayout inputRow = new LinearLayout(ctx);
        inputRow.setOrientation(LinearLayout.HORIZONTAL);
        inputRow.setGravity(Gravity.CENTER_VERTICAL);

        modeToggleBtn = makeChip("ЧАТ", ThemeColors.BG_CHIP, ThemeColors.TEXT_SECONDARY);
        modeToggleBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                radioMode = !radioMode;
                refreshModeButton();
            }
        });
        LinearLayout.LayoutParams modeLp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, UiStyle.dp(ctx, 36));
        modeLp.setMargins(0, 0, UiStyle.dp(ctx, 6), 0);
        inputRow.addView(modeToggleBtn, modeLp);

        inputEdit = new EditText(ctx);
        inputEdit.setHint("Сообщение...");
        inputEdit.setHintTextColor(ThemeColors.TEXT_HINT);
        inputEdit.setTextColor(ThemeColors.TEXT_PRIMARY);
        inputEdit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        inputEdit.setSingleLine(true);
        inputEdit.setImeOptions(EditorInfo.IME_ACTION_SEND);
        inputEdit.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        inputEdit.setBackground(UiStyle.roundBg(ctx, ThemeColors.BG_INPUT, ThemeColors.BORDER_INPUT, 1f, 8f));
        inputEdit.setPadding(UiStyle.dp(ctx, 10), UiStyle.dp(ctx, 6), UiStyle.dp(ctx, 10), UiStyle.dp(ctx, 6));

        inputEdit.setOnTouchListener(new View.OnTouchListener() {
            @Override
            public boolean onTouch(View v, MotionEvent event) {
                if (event.getAction() == MotionEvent.ACTION_UP) setInputFocus(true);
                return false;
            }
        });
        inputEdit.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override
            public boolean onEditorAction(TextView v, int actionId, KeyEvent event) {
                if (actionId == EditorInfo.IME_ACTION_SEND ||
                    (event != null && event.getKeyCode() == KeyEvent.KEYCODE_ENTER && event.getAction() == KeyEvent.ACTION_DOWN)) {
                    dispatchSend();
                    return true;
                }
                return false;
            }
        });
        inputRow.addView(inputEdit, new LinearLayout.LayoutParams(0, UiStyle.dp(ctx, 36), 1f));

        TextView sendBtn = makeChip("➤", ThemeColors.BTN_GREEN, ThemeColors.TEXT_PRIMARY);
        sendBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                dispatchSend();
            }
        });
        LinearLayout.LayoutParams sendLp = new LinearLayout.LayoutParams(UiStyle.dp(ctx, 40), UiStyle.dp(ctx, 36));
        sendLp.setMargins(UiStyle.dp(ctx, 6), 0, 0, 0);
        inputRow.addView(sendBtn, sendLp);
        panelView.addView(inputRow);

        panelParams = new WindowManager.LayoutParams(
            UiStyle.dp(ctx, 315),
            WindowManager.LayoutParams.WRAP_CONTENT,
            overlayWindowType(),
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL,
            PixelFormat.TRANSLUCENT
        );
        panelParams.gravity = Gravity.TOP | Gravity.START;
        panelParams.x = UiStyle.dp(ctx, 12);
        panelParams.y = UiStyle.dp(ctx, 40);

        header.setOnTouchListener(new View.OnTouchListener() {
            private int startX, startY;
            private float touchX, touchY;

            @Override
            public boolean onTouch(View v, MotionEvent e) {
                switch (e.getAction()) {
                    case MotionEvent.ACTION_DOWN:
                        startX = panelParams.x;
                        startY = panelParams.y;
                        touchX = e.getRawX();
                        touchY = e.getRawY();
                        return true;
                    case MotionEvent.ACTION_MOVE:
                        panelParams.x = startX + Math.round(e.getRawX() - touchX);
                        panelParams.y = startY + Math.round(e.getRawY() - touchY);
                        wm.updateViewLayout(panelView, panelParams);
                        return true;
                }
                return false;
            }
        });

        panelView.setVisibility(View.GONE);
        wm.addView(panelView, panelParams);
    }

    private TextView makeChip(String text, int bgColor, int fgColor) {
        TextView tv = new TextView(ctx);
        tv.setText(text);
        tv.setTextColor(fgColor);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(UiStyle.dp(ctx, 8), UiStyle.dp(ctx, 4), UiStyle.dp(ctx, 8), UiStyle.dp(ctx, 4));
        tv.setBackground(UiStyle.roundBg(ctx, bgColor, ThemeColors.BORDER_SUBTLE, 1f, 6f));
        return tv;
    }

    private void dispatchSend() {
        String text = inputEdit.getText().toString().trim();
        inputEdit.setText("");
        setInputFocus(false);
        if (text.length() > 0 && listener != null) {
            listener.onSendRequested(text, radioMode);
        }
    }

    private void setInputFocus(boolean focus) {
        if (inputFocused == focus || panelView == null) return;
        inputFocused = focus;
        if (focus) {
            panelParams.flags &= ~WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE;
            panelParams.softInputMode = WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE;
            wm.updateViewLayout(panelView, panelParams);
            inputEdit.requestFocus();
            InputMethodManager imm = (InputMethodManager) ctx.getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.showSoftInput(inputEdit, InputMethodManager.SHOW_IMPLICIT);
        } else {
            InputMethodManager imm = (InputMethodManager) ctx.getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.hideSoftInputFromWindow(inputEdit.getWindowToken(), 0);
            inputEdit.clearFocus();
            panelParams.flags |= WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE;
            wm.updateViewLayout(panelView, panelParams);
        }
    }

    private void refreshModeButton() {
        if (radioMode) {
            modeToggleBtn.setText("РАЦИЯ");
            modeToggleBtn.setTextColor(ThemeColors.TEXT_PRIMARY);
            modeToggleBtn.setBackground(UiStyle.roundBg(ctx, ThemeColors.BG_RADIO, ThemeColors.ACCENT_RADIO, 1.2f, 6f));
        } else {
            modeToggleBtn.setText("ЧАТ");
            modeToggleBtn.setTextColor(ThemeColors.TEXT_SECONDARY);
            modeToggleBtn.setBackground(UiStyle.roundBg(ctx, ThemeColors.BG_CHIP, ThemeColors.BORDER_SUBTLE, 1f, 6f));
        }
    }

    private void refreshPill() {
        if (pillLabel == null || pillView == null) return;
        String dot = lastStatus.online ? "● " : "○ ";
        pillLabel.setText(dot + "SCP" + (unreadCount > 0 ? (" (" + unreadCount + ")") : ""));
        int border = lastStatus.online ? ThemeColors.ACCENT_GREEN : ThemeColors.ACCENT_WARN;
        pillView.setBackground(UiStyle.roundBg(ctx, ThemeColors.BG_PILL, border, 1.5f, 20f));
    }

    private void refreshHeader() {
        if (headerStatusView == null) return;
        String statusStr = lastStatus.online ? ("ОНЛАЙН (" + lastStatus.onlineCount + ")") : "ОФФЛАЙН";
        String suffix = currentUsername.length() > 0 ? (" • " + currentUsername) : "";
        headerStatusView.setText("SCP • " + statusStr + suffix);
        headerStatusView.setTextColor(lastStatus.online ? ThemeColors.ACCENT_GREEN : ThemeColors.ACCENT_WARN);
    }

    private void trimMessages() {
        while (msgContainer.getChildCount() > MAX_VISIBLE_MESSAGES) {
            msgContainer.removeViewAt(0);
        }
    }

    private void scrollToBottom() {
        if (msgScroll != null) {
            msgScroll.post(new Runnable() {
                @Override
                public void run() {
                    msgScroll.fullScroll(View.FOCUS_DOWN);
                }
            });
        }
    }
}
