package com.lupbyte.ledbridge;

import android.annotation.SuppressLint;
import android.app.*;
import android.content.*;
import android.content.pm.ServiceInfo;
import android.net.wifi.WifiManager;
import android.os.*;
import android.provider.Settings;
import android.util.Log;
import androidx.core.app.NotificationCompat;
import androidx.core.app.ServiceCompat;
import androidx.core.content.ContextCompat;
import java.io.IOException;

/** Owns the strip connection and the API server while the notification is visible. */
public final class BridgeService extends Service implements Api.Light {
    private static final String TAG = "LedBridge", CHANNEL = "bridge";
    private static final String STOP = "com.lupbyte.ledbridge.STOP";
    private static final int NOTIFICATION = 1;

    interface Observer {
        void changed();
    }
    final class LocalBinder extends Binder {
        BridgeService service() { return BridgeService.this; }
    }

    private final Handler main = new Handler(Looper.getMainLooper());
    private final IBinder binder = new LocalBinder();
    private LedController controller;
    private CommandQueue queue;
    private ApiServer server;
    private Lan lan;
    private ClientStore clients;
    private String certificate = "";
    private Observer observer;
    private PowerManager.WakeLock wakeLock;
    private WifiManager.WifiLock wifiLock;
    private WifiManager.MulticastLock multicastLock;
    private boolean started;
    // Null once the listener is up.
    private volatile String lanProblem = "", bluetoothProblem = "";

    static SharedPreferences settings(Context c) {
        return c.getSharedPreferences("settings", MODE_PRIVATE);
    }
    static String phoneName(Context c) {
        String name = Settings.Global.getString(c.getContentResolver(), "device_name");
        return name == null || name.trim().isEmpty() ? Build.MODEL : name.trim();
    }

    @Override
    public IBinder onBind(Intent intent) { return binder; }

    @Override
    public int onStartCommand(Intent intent, int flags, int id) {
        if (intent != null && STOP.equals(intent.getAction())) {
            stop();
            return START_NOT_STICKY;
        }
        try {
            ServiceCompat.startForeground(this, NOTIFICATION, notification(),
                                          Build.VERSION.SDK_INT >= 29
                                              ? ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
                                              : 0);
            if (!started)
                startBridge();
        } catch (Exception e) {
            Log.e(TAG, "Cannot start", e);
            stop();
            return START_NOT_STICKY;
        }
        return START_STICKY;
    }

    private void startBridge() throws Exception {
        started = true;
        SharedPreferences s = settings(this);
        clients = new ClientStore(this);
        certificate = Crypto.hex(Crypto.sha256(Crypto.certificate().getEncoded()));
        controller = new LedController(this, s.getString("strip", null),
                                       s.getString("password", LedProtocol.DEFAULT_PASSWORD),
                                       status -> notifyChanged());
        // The original app also leaves about 50 ms between commands.
        queue = new CommandQueue(controller, controller::family, state -> notifyChanged(), 50);
        holdAwake();
        String name = phoneName(this);
        server = new ApiServer(this, Crypto.serverSockets(),
                               new Api(name, certificate, clients, this), (bluetooth, problem) -> {
                                   if (bluetooth)
                                       bluetoothProblem = problem;
                                   else
                                       lanProblem = problem;
                                   notifyChanged();
                               });
        lan = new Lan(name, certificate);
    }
    /** Without these the phone stops answering soon after its screen turns off. */
    @SuppressLint("WakelockTimeout") // Held exactly as long as the user keeps the bridge running.
    @SuppressWarnings("deprecation") // The newer Wi-Fi mode only works with the screen on.
    private void holdAwake() {
        wakeLock = ((PowerManager)getSystemService(POWER_SERVICE))
                       .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "LedBridge:server");
        wakeLock.acquire();
        WifiManager wifi = (WifiManager)getApplicationContext().getSystemService(WIFI_SERVICE);
        if (wifi == null)
            return;
        wifiLock = wifi.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "LedBridge");
        wifiLock.acquire();
        multicastLock = wifi.createMulticastLock("LedBridge");
        multicastLock.acquire();
    }
    private void stop() {
        ServiceCompat.stopForeground(this, ServiceCompat.STOP_FOREGROUND_REMOVE);
        stopSelf();
    }
    @Override
    public void onDestroy() {
        if (lan != null)
            lan.close();
        if (server != null)
            server.close();
        if (queue != null)
            queue.close();
        if (controller != null)
            controller.close();
        if (multicastLock != null)
            multicastLock.release();
        if (wifiLock != null)
            wifiLock.release();
        if (wakeLock != null)
            wakeLock.release();
        started = false;
        if (observer != null)
            observer.changed();
        super.onDestroy();
    }

    private Notification notification() {
        if (Build.VERSION.SDK_INT >= 26)
            getSystemService(NotificationManager.class)
                .createNotificationChannel(new NotificationChannel(
                    CHANNEL, getString(R.string.channel), NotificationManager.IMPORTANCE_LOW));
        PendingIntent open = PendingIntent.getActivity(this, 0,
                                                       new Intent(this, MainActivity.class),
                                                       PendingIntent.FLAG_IMMUTABLE);
        PendingIntent stop = PendingIntent.getService(
            this, 0, new Intent(this, BridgeService.class).setAction(STOP),
            PendingIntent.FLAG_IMMUTABLE);
        Context localized = ContextCompat.getContextForLanguage(this);
        return new NotificationCompat.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_light)
            .setContentTitle(getString(R.string.app_name))
            .setContentText(controller == null
                                ? localized.getString(R.string.starting)
                                : MainActivity.describe(localized, controller.status(), name()))
            .setContentIntent(open)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
            .addAction(0, localized.getString(R.string.stop), stop)
            .build();
    }
    private void notifyChanged() {
        main.post(() -> {
            if (!started)
                return;
            ((NotificationManager)getSystemService(NOTIFICATION_SERVICE))
                .notify(NOTIFICATION, notification());
            if (observer != null)
                observer.changed();
        });
    }

    // Used by the activity, on the main thread.
    boolean running() { return started; }
    void observe(Observer o) { observer = o; }
    ClientStore clients() { return clients; }
    String certificate() { return certificate; }
    String lanProblem() { return lanProblem; }
    String bluetoothProblem() { return bluetoothProblem; }
    void removeClient(String id) throws Exception {
        clients.remove(id);
        server.dropClients();
    }
    void configure(String strip, String password) {
        if (!strip.equals(controller.deviceName()))
            queue.forget();
        controller.configure(strip, password);
    }
    void retry() { controller.restart(); }

    // Api.Light, called from API threads too.
    @Override
    public String name() { return controller.deviceName(); }
    @Override
    public LedProtocol.Family family() { return controller.family(); }
    @Override
    public LedController.Status status() { return controller.status(); }
    @Override
    public LedState state() { return queue.state(); }
    @Override
    public CommandQueue.Batch submit(LedState change) throws IOException {
        return queue.submit(change);
    }
}
