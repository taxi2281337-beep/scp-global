package com.scpglobal.overlay.ui;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.view.WindowManager;

import com.scpglobal.overlay.R;
import com.scpglobal.overlay.data.AppPrefs;
import com.scpglobal.overlay.data.FirebaseRepository;
import com.scpglobal.overlay.domain.ChatMessage;
import com.scpglobal.overlay.domain.PlayerInfo;
import com.scpglobal.overlay.domain.ProximityFilter;
import com.scpglobal.overlay.domain.ServerStatus;

import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;

public class OverlayService extends Service implements OverlayViewController.Listener {
    public static final String ACTION_START = "com.scpglobal.overlay.START";
    public static final String ACTION_TOGGLE = "com.scpglobal.overlay.TOGGLE";
    public static final String ACTION_STOP = "com.scpglobal.overlay.STOP";

    private static final String CHANNEL_ID = "scp_global_overlay_channel";
    private static final int NOTIF_ID = 4124;

    private AppPrefs prefs;
    private FirebaseRepository repo;
    private OverlayViewController viewController;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService pollExec = Executors.newSingleThreadExecutor();
    private final ExecutorService sendExec = Executors.newSingleThreadExecutor();
    private final AtomicBoolean running = new AtomicBoolean(false);

    private volatile Map<String, PlayerInfo> playersMap = new HashMap<String, PlayerInfo>();

    @Override
    public void onCreate() {
        super.onCreate();
        prefs = new AppPrefs(this);
        repo = new FirebaseRepository(prefs);
        WindowManager wm = (WindowManager) getSystemService(WINDOW_SERVICE);
        viewController = new OverlayViewController(this, wm, prefs.isProximityEnabled(), this);

        startForegroundNotification();
        viewController.attach();
        startNetworkLoop();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && intent.getAction() != null) {
            String act = intent.getAction();
            if (ACTION_STOP.equals(act)) {
                stopSelf();
                return START_NOT_STICKY;
            } else if (ACTION_TOGGLE.equals(act)) {
                mainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        viewController.togglePanel();
                    }
                });
            }
        }
        return START_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public void onDestroy() {
        running.set(false);
        pollExec.shutdownNow();
        sendExec.shutdownNow();
        if (viewController != null) {
            viewController.detach();
        }
        super.onDestroy();
    }

    @Override
    public void onProximityToggled(boolean enabled) {
        prefs.setProximityEnabled(enabled);
    }

    @Override
    public void onSendRequested(final String text, final boolean radioMode) {
        if (!prefs.isVerified()) {
            viewController.addSystemMessage("Сначала привяжи аккаунт Roblox в главном окне SCP Global.");
            return;
        }
        final String uid = prefs.getUserId();
        final String myName = prefs.getUsername();
        final String mode = radioMode ? "radio" : "normal";
        final String channel = radioMode ? "SITE" : "";
        PlayerInfo me = playersMap.get(uid);
        final String team = me != null ? me.team : "";

        ChatMessage localMsg = new ChatMessage(
            "", uid, myName, team, text, mode, channel, System.currentTimeMillis() / 1000L
        );
        viewController.appendChatMessage(localMsg);

        sendExec.execute(new Runnable() {
            @Override
            public void run() {
                String[] err = new String[1];
                String id = repo.sendMessage(uid, myName, team, text, mode, channel, err);
                if (id == null) {
                    final String msgErr = err[0] != null ? err[0] : "ошибка сети";
                    mainHandler.post(new Runnable() {
                        @Override
                        public void run() {
                            viewController.addSystemMessage("Не отправлено: " + msgErr);
                        }
                    });
                }
            }
        });
    }

    private void startForegroundNotification() {
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= 26 && nm != null) {
            NotificationChannel ch = new NotificationChannel(
                CHANNEL_ID,
                getString(R.string.notif_channel_name),
                NotificationManager.IMPORTANCE_LOW
            );
            ch.setDescription(getString(R.string.notif_channel_desc));
            nm.createNotificationChannel(ch);
        }

        int piFlags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= 23) {
            piFlags |= PendingIntent.FLAG_IMMUTABLE;
        }

        PendingIntent openPi = PendingIntent.getActivity(this, 1, new Intent(this, MainActivity.class), piFlags);
        Intent toggleIntent = new Intent(this, OverlayService.class).setAction(ACTION_TOGGLE);
        PendingIntent togglePi = PendingIntent.getService(this, 2, toggleIntent, piFlags);
        Intent stopIntent = new Intent(this, OverlayService.class).setAction(ACTION_STOP);
        PendingIntent stopPi = PendingIntent.getService(this, 3, stopIntent, piFlags);

        Notification.Builder nb = (Build.VERSION.SDK_INT >= 26)
            ? new Notification.Builder(this, CHANNEL_ID)
            : new Notification.Builder(this);

        Notification notif = nb.setSmallIcon(R.mipmap.ic_launcher)
            .setContentTitle(getString(R.string.notif_title))
            .setContentText(getString(R.string.notif_text))
            .setOngoing(true)
            .setContentIntent(openPi)
            .addAction(0, "Чат", togglePi)
            .addAction(0, "Выход", stopPi)
            .build();

        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(NOTIF_ID, notif, 0x40000000);
        } else {
            startForeground(NOTIF_ID, notif);
        }
    }

    private void startNetworkLoop() {
        running.set(true);
        pollExec.execute(new Runnable() {
            @Override
            public void run() {
                repo.authenticate();
                if (prefs.isVerified()) {
                    repo.bindVerifiedAccount(prefs.getUserId(), prefs.getUsername());
                }
                repo.pollMessages(true, null);

                int tick = 0;
                long backoffMs = 1000L;
                while (running.get()) {
                    try {
                        if (tick % 4 == 0) {
                            playersMap = repo.fetchPlayers();
                        }
                        if (tick % 6 == 0) {
                            final ServerStatus st = repo.fetchServerStatus();
                            final String uname = prefs.getUsername();
                            mainHandler.post(new Runnable() {
                                @Override
                                public void run() {
                                    viewController.updateServerStatus(st, uname);
                                }
                            });
                        }

                        boolean[] okFlag = new boolean[1];
                        final List<ChatMessage> fresh = repo.pollMessages(false, okFlag);
                        backoffMs = okFlag[0] ? 1000L : Math.min(5000L, backoffMs + 1000L);

                        if (!fresh.isEmpty()) {
                            mainHandler.post(new Runnable() {
                                @Override
                                public void run() {
                                    String myUid = prefs.getUserId();
                                    boolean prox = prefs.isProximityEnabled();
                                    for (ChatMessage raw : fresh) {
                                        PlayerInfo p = playersMap.get(raw.senderId);
                                        ChatMessage resolved = (p != null) ? raw.withResolvedSender(p.username, p.team) : raw;
                                        if (ProximityFilter.isVisible(resolved, myUid, playersMap, prox)) {
                                            viewController.appendChatMessage(resolved);
                                        }
                                    }
                                }
                            });
                        }

                        tick++;
                        Thread.sleep(backoffMs);
                    } catch (InterruptedException ie) {
                        break;
                    } catch (Exception ignored) {
                        try {
                            Thread.sleep(2000L);
                        } catch (InterruptedException ie2) {
                            break;
                        }
                    }
                }
            }
        });
    }
}
