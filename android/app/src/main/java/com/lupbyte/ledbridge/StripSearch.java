package com.lupbyte.ledbridge;

import android.annotation.SuppressLint;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.le.*;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import java.util.*;

/** Lists the LED controllers nearby. Everything happens on the main thread. */
@SuppressLint("MissingPermission") // The caller checks LedController.blocked() first.
final class StripSearch implements AutoCloseable {
    static final class Found {
        final String name;
        int signal;
        Found(String name, int signal) {
            this.name = name;
            this.signal = signal;
        }
    }

    private final Handler main = new Handler(Looper.getMainLooper());
    private final List<Found> found;
    private final Runnable changed;
    private BluetoothLeScanner scanner;

    private final ScanCallback callback = new ScanCallback() {
        @Override
        public void onScanResult(int type, ScanResult result) {
            ScanRecord record = result.getScanRecord();
            String name = record == null ? null : record.getDeviceName();
            if (LedProtocol.accepted(name))
                main.post(() -> add(name, result.getRssi()));
        }
    };

    /** Adds to the given list and never reorders it, so nothing moves under the user's finger. */
    StripSearch(Context context, List<Found> found, Runnable changed) {
        this.found = found;
        this.changed = changed;
        BluetoothAdapter adapter = LedController.adapter(context);
        scanner = adapter == null ? null : adapter.getBluetoothLeScanner();
        if (scanner != null)
            scanner.startScan(
                null,
                new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),
                callback);
    }
    private void add(String name, int signal) {
        if (scanner == null)
            return;
        for (Found f : found)
            if (f.name.equals(name)) {
                // Redrawing the list drops a tap that is in progress, so ignore small fluctuations.
                if (Math.abs(f.signal - signal) >= 10) {
                    f.signal = signal;
                    changed.run();
                }
                return;
            }
        found.add(new Found(name, signal));
        changed.run();
    }
    @Override
    public void close() {
        BluetoothLeScanner s = scanner;
        scanner = null;
        try {
            if (s != null)
                s.stopScan(callback);
        } catch (IllegalStateException bluetoothOff) {
            // The scan ended with the adapter.
        }
    }
}
