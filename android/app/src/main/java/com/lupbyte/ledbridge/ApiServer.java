package com.lupbyte.ledbridge;

import android.annotation.SuppressLint;
import android.bluetooth.*;
import android.content.Context;
import androidx.core.content.ContextCompat;
import java.io.*;
import java.net.*;
import java.util.*;
import java.util.concurrent.*;
import javax.net.ssl.SSLServerSocketFactory;

/**
 * Listens on the LAN (TLS) and on Bluetooth (an encrypted serial channel). This app only ever
 * accepts connections; nothing in it opens one to another host.
 */
final class ApiServer implements AutoCloseable {
    static final UUID BLUETOOTH_SERVICE = UUID.fromString("4c454442-7269-6467-6500-000000000001");
    private static final int IDLE_TIMEOUT_MS = 60000;

    interface Listener {
        /** Null means that listener is up; otherwise why it is not. */
        void listening(boolean bluetooth, String problem);
    }

    private final Context context;
    private final Http.Handler handler;
    private final Listener listener;
    private final ExecutorService workers = new ThreadPoolExecutor(
        0, 16, 30, TimeUnit.SECONDS, new SynchronousQueue<>(),
        r -> new Thread(r, "led-api-client"));
    private final Set<Closeable> open = new HashSet<>();
    private boolean closed;

    ApiServer(Context context, SSLServerSocketFactory tls, Http.Handler handler,
              Listener listener) {
        this.context = context;
        this.handler = handler;
        this.listener = listener;
        new Thread(() -> listen(false, () -> acceptLan(tls)), "led-api-lan").start();
        new Thread(() -> listen(true, this::acceptBluetooth), "led-api-bluetooth").start();
    }

    private interface Acceptor {
        void run() throws IOException;
    }
    /** Keeps a listener alive; both can fail for a while, e.g. when Bluetooth is switched off. */
    private void listen(boolean bluetooth, Acceptor acceptor) {
        while (!isClosed()) {
            try {
                acceptor.run();
            } catch (IOException | SecurityException e) {
                if (isClosed())
                    return;
                listener.listening(bluetooth, e.getMessage());
            }
            try {
                Thread.sleep(5000);
            } catch (InterruptedException e) {
                return;
            }
        }
    }
    private void acceptLan(SSLServerSocketFactory tls) throws IOException {
        ServerSocket server = track(tls.createServerSocket());
        try {
            server.setReuseAddress(true);
            server.bind(new InetSocketAddress(Lan.API_PORT));
            listener.listening(false, null);
            while (true) {
                Socket socket = track(server.accept());
                try {
                    if (!Lan.allowed(socket.getInetAddress())) {
                        release(socket);
                        continue;
                    }
                    socket.setSoTimeout(IDLE_TIMEOUT_MS);
                    socket.setTcpNoDelay(true);
                } catch (SocketException hungUp) {
                    release(socket);
                    continue;
                }
                handle(socket, () -> Http.serve(socket.getInputStream(),
                                                socket.getOutputStream(), handler));
            }
        } finally {
            release(server);
        }
    }
    @SuppressLint("MissingPermission") // A missing permission is reported through listen().
    private void acceptBluetooth() throws IOException {
        BluetoothAdapter adapter = LedController.adapter(context);
        if (adapter == null || !adapter.isEnabled())
            throw new IOException(
                ContextCompat.getContextForLanguage(context).getString(R.string.status_bluetooth_off));
        BluetoothServerSocket server =
            track(adapter.listenUsingRfcommWithServiceRecord("LED Bridge", BLUETOOTH_SERVICE));
        try {
            listener.listening(true, null);
            while (true) {
                BluetoothSocket socket = track(server.accept());
                handle(socket, () -> Http.serve(socket.getInputStream(),
                                                socket.getOutputStream(), handler));
            }
        } finally {
            release(server);
        }
    }
    private void handle(Closeable socket, Acceptor work) {
        try {
            workers.execute(() -> {
                try {
                    work.run();
                } catch (IOException ignored) {
                    // The client went away.
                } finally {
                    release(socket);
                }
            });
        } catch (RejectedExecutionException tooManyClients) {
            release(socket);
        }
    }

    private synchronized boolean isClosed() { return closed; }
    private synchronized <T extends Closeable> T track(T socket) throws IOException {
        if (closed) {
            socket.close();
            throw new IOException("The server is stopped");
        }
        open.add(socket);
        return socket;
    }
    private void release(Closeable socket) {
        synchronized (this) {
            open.remove(socket);
        }
        try {
            socket.close();
        } catch (IOException ignored) {
        }
    }
    /** Ends every connection, e.g. after a device was removed; clients simply reconnect. */
    void dropClients() {
        List<Closeable> sockets = new ArrayList<>();
        synchronized (this) {
            for (Closeable c : open)
                if (!(c instanceof ServerSocket) && !(c instanceof BluetoothServerSocket))
                    sockets.add(c);
        }
        for (Closeable c : sockets)
            release(c);
    }
    @Override
    public void close() {
        List<Closeable> sockets;
        synchronized (this) {
            closed = true;
            sockets = new ArrayList<>(open);
        }
        for (Closeable c : sockets)
            release(c);
        workers.shutdown();
    }
}
