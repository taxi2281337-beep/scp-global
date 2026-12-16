package com.scpglobal.overlay.ui;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.text.InputFilter;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.scpglobal.overlay.data.AppPrefs;
import com.scpglobal.overlay.data.FirebaseRepository;
import com.scpglobal.overlay.domain.ServerStatus;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class MainActivity extends Activity {
    private AppPrefs prefs;
    private FirebaseRepository repo;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService ioExec = Executors.newSingleThreadExecutor();

    private TextView accountBadge;
    private TextView serverBadge;
    private TextView statusText;
    private EditText nickInput;
    private EditText codeInput;
    private Button permBtn;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        prefs = new AppPrefs(this);
        repo = new FirebaseRepository(prefs);

        buildUi();
        requestNotificationPermissionIfNeeded();
        initBackendAsync();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshUiState();
    }

    @Override
    protected void onDestroy() {
        ioExec.shutdownNow();
        super.onDestroy();
    }

    private void requestNotificationPermissionIfNeeded() {
        if (Build.VERSION.SDK_INT >= 33 &&
            checkSelfPermission("android.permission.POST_NOTIFICATIONS") != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{"android.permission.POST_NOTIFICATIONS"}, 101);
        }
    }

    private void initBackendAsync() {
        ioExec.execute(new Runnable() {
            @Override
            public void run() {
                repo.authenticate();
                final ServerStatus st = repo.fetchServerStatus();
                mainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        if (st.online) {
                            serverBadge.setText("● Сервер ОНЛАЙН • Игроков: " + st.onlineCount);
                            serverBadge.setTextColor(ThemeColors.ACCENT_GREEN);
                        } else {
                            serverBadge.setText("○ Сервер не отвечает (зайди на карту с аддоном)");
                            serverBadge.setTextColor(ThemeColors.ACCENT_WARN);
                        }
                    }
                });
            }
        });
    }

    private void buildUi() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(ThemeColors.BG_ROOT);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = UiStyle.dp(this, 18);
        root.setPadding(pad, UiStyle.dp(this, 24), pad, pad);
        scroll.addView(root);

        TextView title = new TextView(this);
        title.setText("SCP GLOBAL • ANDROID");
        title.setTextColor(ThemeColors.TEXT_PRIMARY);
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        serverBadge = new TextView(this);
        serverBadge.setText("Подключение к Firebase...");
        serverBadge.setTextColor(ThemeColors.TEXT_MUTED);
        serverBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        serverBadge.setPadding(0, UiStyle.dp(this, 4), 0, UiStyle.dp(this, 14));
        root.addView(serverBadge);

        LinearLayout card1 = makeCard();
        root.addView(card1, makeCardLp());
        card1.addView(makeSectionTitle("1. Привязка аккаунта Roblox"));

        accountBadge = new TextView(this);
        accountBadge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        accountBadge.setPadding(0, UiStyle.dp(this, 4), 0, UiStyle.dp(this, 10));
        card1.addView(accountBadge);

        nickInput = makeEdit("Ник или ID в Roblox (нужно быть на сервере)");
        nickInput.setText(prefs.getUsername());
        card1.addView(nickInput, makeFieldLp());

        Button reqCodeBtn = makeBtn("Получить 4-значный код в игре", ThemeColors.BTN_BLUE, ThemeColors.TEXT_PRIMARY);
        reqCodeBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { onRequestCode(); }
        });
        card1.addView(reqCodeBtn, makeBtnLp());

        codeInput = makeEdit("Введи 4 цифры кода над головой персонажа");
        codeInput.setInputType(InputType.TYPE_CLASS_NUMBER);
        codeInput.setFilters(new InputFilter[]{new InputFilter.LengthFilter(4)});
        card1.addView(codeInput, makeFieldLp());

        Button verifyBtn = makeBtn("Подтвердить код", ThemeColors.BTN_GREEN, ThemeColors.TEXT_PRIMARY);
        verifyBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { onVerifyCode(); }
        });
        card1.addView(verifyBtn, makeBtnLp());

        statusText = new TextView(this);
        statusText.setTextColor(ThemeColors.TEXT_SECONDARY);
        statusText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        statusText.setPadding(0, UiStyle.dp(this, 8), 0, 0);
        card1.addView(statusText);

        LinearLayout card2 = makeCard();
        root.addView(card2, makeCardLp());
        card2.addView(makeSectionTitle("2. Оверлей поверх Roblox"));

        permBtn = makeBtn("Выдать право «Поверх других окон»", ThemeColors.BTN_WARN, ThemeColors.TEXT_PRIMARY);
        permBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { openOverlayPermissionSettings(); }
        });
        card2.addView(permBtn, makeBtnLp());

        Button startBtn = makeBtn("ЗАПУСТИТЬ ОВЕРЛЕЙ", ThemeColors.BTN_START, ThemeColors.TEXT_PRIMARY);
        startBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) { onStartOverlay(); }
        });
        card2.addView(startBtn, makeBtnLp());

        Button robloxBtn = makeBtn("Запустить Roblox", ThemeColors.BTN_ROBLOX, ThemeColors.TEXT_PRIMARY);
        robloxBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Intent launch = getPackageManager().getLaunchIntentForPackage("com.roblox.client");
                if (launch != null) {
                    startActivity(launch);
                } else {
                    statusText.setText("Roblox не установлен на этом устройстве.");
                }
            }
        });
        card2.addView(robloxBtn, makeBtnLp());

        Button stopBtn = makeBtn("Остановить оверлей", ThemeColors.BTN_STOP, ThemeColors.TEXT_SECONDARY);
        stopBtn.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                startService(new Intent(MainActivity.this, OverlayService.class).setAction(OverlayService.ACTION_STOP));
                statusText.setText("Оверлей остановлен.");
            }
        });
        card2.addView(stopBtn, makeBtnLp());

        setContentView(scroll);
        refreshUiState();
    }

    private LinearLayout makeCard() {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        int p = UiStyle.dp(this, 14);
        box.setPadding(p, p, p, p);
        box.setBackground(UiStyle.roundBg(this, ThemeColors.BG_CARD, ThemeColors.BORDER_DEFAULT, 1.1f, 12f));
        return box;
    }

    private LinearLayout.LayoutParams makeCardLp() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        );
        lp.setMargins(0, 0, 0, UiStyle.dp(this, 14));
        return lp;
    }

    private TextView makeSectionTitle(String txt) {
        TextView tv = new TextView(this);
        tv.setText(txt);
        tv.setTextColor(ThemeColors.TEXT_PRIMARY);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        return tv;
    }

    private EditText makeEdit(String hint) {
        EditText et = new EditText(this);
        et.setHint(hint);
        et.setHintTextColor(ThemeColors.TEXT_HINT);
        et.setTextColor(ThemeColors.TEXT_PRIMARY);
        et.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        et.setSingleLine(true);
        et.setBackground(UiStyle.roundBg(this, ThemeColors.BG_INPUT, ThemeColors.BORDER_INPUT, 1f, 8f));
        et.setPadding(UiStyle.dp(this, 12), UiStyle.dp(this, 10), UiStyle.dp(this, 12), UiStyle.dp(this, 10));
        return et;
    }

    private LinearLayout.LayoutParams makeFieldLp() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        );
        lp.setMargins(0, UiStyle.dp(this, 8), 0, 0);
        return lp;
    }

    private Button makeBtn(String label, int bgColor, int fgColor) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(fgColor);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setGravity(Gravity.CENTER);
        b.setBackground(UiStyle.roundBg(this, bgColor, ThemeColors.BORDER_SUBTLE, 0.8f, 8f));
        return b;
    }

    private LinearLayout.LayoutParams makeBtnLp() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            UiStyle.dp(this, 44)
        );
        lp.setMargins(0, UiStyle.dp(this, 10), 0, 0);
        return lp;
    }

    private void refreshUiState() {
        if (prefs.isVerified()) {
            accountBadge.setText("✓ Привязан: " + prefs.getUsername() + " (ID: " + prefs.getUserId() + ")");
            accountBadge.setTextColor(ThemeColors.ACCENT_GREEN);
        } else {
            accountBadge.setText("Аккаунт не привязан");
            accountBadge.setTextColor(ThemeColors.ACCENT_WARN);
        }
        boolean canOverlay = (Build.VERSION.SDK_INT < 23) || Settings.canDrawOverlays(this);
        permBtn.setVisibility(canOverlay ? View.GONE : View.VISIBLE);
    }

    private void openOverlayPermissionSettings() {
        if (Build.VERSION.SDK_INT >= 23) {
            startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + getPackageName())));
        }
    }

    private void onRequestCode() {
        final String nick = nickInput.getText().toString().trim();
        if (nick.length() == 0) {
            statusText.setText("Введи ник в Roblox.");
            return;
        }
        statusText.setText("Отправляю запрос на сервер...");
        ioExec.execute(new Runnable() {
            @Override
            public void run() {
                final FirebaseRepository.ResolveResult res = repo.requestInGameVerifyCode(nick);
                mainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        if (res.ok) {
                            nickInput.setText(res.username);
                            statusText.setText("Код отправлен! Посмотри табличку «КОД: XXXX» над головой персонажа на сервере.");
                        } else {
                            statusText.setText("Ошибка: " + res.error);
                        }
                    }
                });
            }
        });
    }

    private void onVerifyCode() {
        final String nick = nickInput.getText().toString().trim();
        final String code = codeInput.getText().toString().trim();
        statusText.setText("Проверяю код...");
        ioExec.execute(new Runnable() {
            @Override
            public void run() {
                final FirebaseRepository.VerifyResult vr = repo.verifyInGameCode(nick, code);
                mainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        if (vr.verified) {
                            prefs.saveVerifiedAccount(vr.userId, vr.username);
                            codeInput.setText("");
                            statusText.setText("Готово! Аккаунт " + vr.username + " привязан.");
                            refreshUiState();
                        } else {
                            statusText.setText("Ошибка: " + vr.error);
                        }
                    }
                });
            }
        });
    }

    private void onStartOverlay() {
        if (Build.VERSION.SDK_INT >= 23 && !Settings.canDrawOverlays(this)) {
            statusText.setText("Сначала разреши «Поверх других окон» для SCP Global.");
            openOverlayPermissionSettings();
            return;
        }
        Intent svc = new Intent(this, OverlayService.class).setAction(OverlayService.ACTION_START);
        if (Build.VERSION.SDK_INT >= 26) {
            startForegroundService(svc);
        } else {
            startService(svc);
        }
        statusText.setText("Оверлей запущен! Можешь сворачивать и заходить в Roblox.");
    }
}
