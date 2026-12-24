package com.lupbyte.ledbridge;

import android.Manifest;
import android.annotation.SuppressLint;
import android.bluetooth.*;
import android.bluetooth.le.*;
import android.content.*;
import android.content.pm.PackageManager;
import android.location.LocationManager;
import android.os.*;
import androidx.core.content.ContextCompat;
import androidx.core.location.LocationManagerCompat;
import java.io.IOException;
import java.util.*;

/**
 * Keeps one Bluetooth LE connection to the strip: scan by name, connect, log in, and reconnect
 * whenever it drops. All connection state is owned by the "led-bluetooth" thread.
 */
@SuppressLint("MissingPermission") // Checked in attempt(); revoking a permission restarts the app.
final class LedController implements CommandQueue.Link, AutoCloseable {
    enum Status {
        STOPPED,
        NO_STRIP,
        NO_PERMISSION,
        BLUETOOTH_OFF,
        LOCATION_OFF,
        SEARCHING,
        CONNECTING,
        READY,
        WRONG_PASSWORD
    }
    interface Listener {
        void statusChanged(Status status);
    }
    static final class NotConnected extends IOException {
        NotConnected() { super("The LED strip is not connected"); }
    }

    private static final int[] RETRY_SECONDS = {2, 7, 7, 15, 30};
    private static final long STEP_TIMEOUT_MS = 15000, WRITE_TIMEOUT_MS = 2000;

    private final Context context;
    private final Listener listener;
    private final HandlerThread thread = new HandlerThread("led-bluetooth");
    private final Handler handler;
    private final Object writeLock = new Object();
    private volatile Status status = Status.STOPPED;
    private volatile String deviceName, password;
    private volatile BluetoothGatt gatt;
    private volatile BluetoothGattCharacteristic characteristic;
    private Integer writeResult;
    private BluetoothLeScanner scanner;
    private int failures;

    private final Runnable attempt = this::attempt;
    private final Runnable timeout = this::retry;
    private final BroadcastReceiver adapterChanges = new BroadcastReceiver() {
        @Override
        public void onReceive(Context c, Intent intent) {
            int s = intent.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.ERROR);
            if (s == BluetoothAdapter.STATE_ON || s == BluetoothAdapter.STATE_TURNING_OFF)
                restart();
        }
    };

    LedController(Context context, String deviceName, String password, Listener listener) {
        this.context = context;
        this.deviceName = deviceName;
        this.password = password;
        this.listener = listener;
        thread.start();
        handler = new Handler(thread.getLooper());
        ContextCompat.registerReceiver(context, adapterChanges,
                                       new IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED),
                                       ContextCompat.RECEIVER_EXPORTED);
        handler.post(attempt);
    }
    Status status() { return status; }
    /** Null until the user has chosen a strip. */
    String deviceName() { return deviceName; }
    LedProtocol.Family family() { return LedProtocol.family(deviceName); }
    void configure(String deviceName, String password) {
        this.deviceName = deviceName;
        this.password = password;
        restart();
    }
    /** Drops whatever is in progress and tries again now. */
    void restart() {
        handler.post(() -> {
            failures = 0;
            disconnect();
            handler.post(attempt);
        });
    }
    @Override
    public void close() {
        context.unregisterReceiver(adapterChanges);
        handler.post(() -> {
            disconnect();
            setStatus(Status.STOPPED);
            thread.quitSafely();
        });
    }

    static String[] permissions() {
        return Build.VERSION.SDK_INT >= 31
            ? new String[] {Manifest.permission.BLUETOOTH_SCAN,
                            Manifest.permission.BLUETOOTH_CONNECT}
            : new String[] {Manifest.permission.ACCESS_FINE_LOCATION};
    }
    static boolean permitted(Context context) {
        for (String p : permissions())
            if (ContextCompat.checkSelfPermission(context, p) != PackageManager.PERMISSION_GRANTED)
                return false;
        return true;
    }
    static BluetoothAdapter adapter(Context context) {
        BluetoothManager m = (BluetoothManager)context.getSystemService(Context.BLUETOOTH_SERVICE);
        return m == null ? null : m.getAdapter();
    }

    private void setStatus(Status s) {
        if (status == s)
            return;
        status = s;
        listener.statusChanged(s);
    }
    /** What keeps Android from finding Bluetooth devices, or null. */
    static Status blocked(Context context) {
        if (!permitted(context))
            return Status.NO_PERMISSION;
        BluetoothAdapter adapter = adapter(context);
        if (adapter == null || !adapter.isEnabled())
            return Status.BLUETOOTH_OFF;
        if (Build.VERSION.SDK_INT < 31 &&
            !LocationManagerCompat.isLocationEnabled(
                (LocationManager)context.getSystemService(Context.LOCATION_SERVICE)))
            return Status.LOCATION_OFF;
        return null;
    }
    private void attempt() {
        if (deviceName == null) {
            setStatus(Status.NO_STRIP);
            return;
        }
        Status blocked = blocked(context);
        if (blocked == null)
            scanner = adapter(context).getBluetoothLeScanner();
        if (blocked == null && scanner == null)
            blocked = Status.BLUETOOTH_OFF;
        if (blocked != null) {
            setStatus(blocked);
            handler.postDelayed(attempt, 5000);
            return;
        }
        setStatus(Status.SEARCHING);
        handler.postDelayed(timeout, STEP_TIMEOUT_MS);
        // Only filtered scans run while the screen is off, but some phones miss names that arrive in
        // the scan response when filtering, so every other attempt scans without a filter.
        scanner.startScan(
            failures % 2 == 0 ? Collections.singletonList(
                                    new ScanFilter.Builder().setDeviceName(deviceName).build())
                              : null,
            new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),
            scanCallback);
    }
    private void stopScan() {
        BluetoothLeScanner s = scanner;
        scanner = null;
        if (s == null)
            return;
        try {
            s.stopScan(scanCallback);
        } catch (IllegalStateException bluetoothOff) {
            // The scan ended with the adapter.
        }
    }
    private void disconnect() {
        handler.removeCallbacks(attempt);
        handler.removeCallbacks(timeout);
        stopScan();
        BluetoothGatt g = gatt;
        gatt = null;
        characteristic = null;
        if (g != null) {
            g.disconnect();
            g.close();
        }
        synchronized (writeLock) {
            writeLock.notifyAll();
        }
    }
    private void retry() {
        disconnect();
        setStatus(Status.SEARCHING);
        int delay = RETRY_SECONDS[Math.min(failures++, RETRY_SECONDS.length - 1)];
        handler.postDelayed(attempt, delay * 1000L);
    }
    private void login() {
        characteristic = gatt.getService(LedProtocol.SERVICE)
                             .getCharacteristic(LedProtocol.CHARACTERISTIC);
        // The original app also waits before logging in; the controller needs a moment.
        handler.postDelayed(() -> {
            BluetoothGatt g = gatt;
            if (g == null || characteristic == null)
                return;
            if (!send(g, LedProtocol.login(password, Calendar.getInstance())))
                retry();
        }, 300);
    }

    private final ScanCallback scanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int type, ScanResult result) {
            ScanRecord record = result.getScanRecord();
            if (record == null || !deviceName.equals(record.getDeviceName()))
                return;
            handler.post(() -> {
                if (scanner == null || gatt != null)
                    return;
                stopScan();
                handler.removeCallbacks(timeout);
                handler.postDelayed(timeout, STEP_TIMEOUT_MS);
                setStatus(Status.CONNECTING);
                gatt = result.getDevice().connectGatt(context, false, gattCallback,
                                                      BluetoothDevice.TRANSPORT_LE);
            });
        }
        @Override
        public void onScanFailed(int error) {
            handler.post(() -> {
                if (scanner != null)
                    retry();
            });
        }
    };

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        /** Runs on our thread, and only if this connection is still the current one. */
        private void on(BluetoothGatt source, Runnable action) {
            handler.post(() -> {
                if (source == gatt)
                    action.run();
            });
        }
        @Override
        public void onConnectionStateChange(BluetoothGatt g, int result, int state) {
            on(g, () -> {
                if (result != BluetoothGatt.GATT_SUCCESS ||
                    state != BluetoothProfile.STATE_CONNECTED || !g.discoverServices())
                    retry();
            });
        }
        @Override
        public void onServicesDiscovered(BluetoothGatt g, int result) {
            on(g, () -> {
                BluetoothGattService service = g.getService(LedProtocol.SERVICE);
                BluetoothGattCharacteristic c =
                    service == null ? null : service.getCharacteristic(LedProtocol.CHARACTERISTIC);
                if (c == null) {
                    retry();
                    return;
                }
                // Only listen; do not write the descriptor that asks for notifications. The strip
                // sometimes never answers that, which would block every command after it.
                g.setCharacteristicNotification(c, true);
                login();
            });
        }
        @Override
        public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic c,
                                          int result) {
            if (g != gatt)
                return;
            synchronized (writeLock) {
                writeResult = result;
                writeLock.notifyAll();
            }
            on(g, () -> {
                if (status != Status.CONNECTING)
                    return;
                if (result != BluetoothGatt.GATT_SUCCESS) {
                    retry();
                    return;
                }
                handler.removeCallbacks(timeout);
                failures = 0;
                setStatus(Status.READY);
            });
        }
        @Override
        @SuppressWarnings("deprecation") // The replacement only exists on Android 13+.
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            byte[] reply = c.getValue();
            on(g, () -> {
                if (LedProtocol.passwordRejected(reply))
                    setStatus(Status.WRONG_PASSWORD);
            });
        }
    };

    @SuppressWarnings("deprecation") // The replacements only exist on Android 13+.
    private boolean send(BluetoothGatt g, byte[] command) {
        BluetoothGattCharacteristic c = characteristic;
        if (c == null)
            return false;
        int type = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE;
        if (Build.VERSION.SDK_INT >= 33)
            return g.writeCharacteristic(c, command, type) == BluetoothStatusCodes.SUCCESS;
        c.setWriteType(type);
        c.setValue(command);
        return g.writeCharacteristic(c);
    }

    @Override
    public void write(byte[] command) throws IOException {
        long deadline = SystemClock.elapsedRealtime() + WRITE_TIMEOUT_MS;
        synchronized (writeLock) {
            BluetoothGatt g = gatt;
            if (g == null || (status != Status.READY && status != Status.WRONG_PASSWORD))
                throw new NotConnected();
            writeResult = null;
            if (!send(g, command))
                throw new IOException("Android could not send the Bluetooth command");
            try {
                while (writeResult == null && g == gatt) {
                    long left = deadline - SystemClock.elapsedRealtime();
                    if (left <= 0)
                        throw new IOException("The strip did not respond in time");
                    writeLock.wait(left);
                }
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                throw new IOException("The LED service is stopped");
            }
            if (g != gatt)
                throw new NotConnected();
            if (writeResult != BluetoothGatt.GATT_SUCCESS)
                throw new IOException("Bluetooth write failed (" + writeResult + ")");
        }
    }
}
