package com.lupbyte.ledbridge;

import java.io.IOException;

/**
 * Sends changes to the strip one command at a time. Changes that arrive while the radio is busy
 * are merged, so dragging a slider never builds up a backlog.
 */
final class CommandQueue implements AutoCloseable {
    interface Link {
        /** Returns once the radio has taken the command; throws if it could not. */
        void write(byte[] command) throws IOException;
    }
    interface Strip {
        LedProtocol.Family family();
    }
    interface Listener {
        void stateChanged(LedState state);
    }
    static final class Batch {
        private final LedState change = new LedState();
        private boolean done;
        private IOException error;
        private synchronized void finish(IOException e) {
            done = true;
            error = e;
            notifyAll();
        }
        synchronized void await(long millis) throws IOException, InterruptedException {
            long deadline = System.nanoTime() + millis * 1000000L;
            while (!done) {
                long left = (deadline - System.nanoTime()) / 1000000L;
                if (left <= 0)
                    throw new IOException("The strip did not respond in time");
                wait(left);
            }
            if (error != null)
                throw error;
        }
    }

    private final Link link;
    private final Strip strip;
    private final Listener listener;
    private final long spacingMillis;
    private final Thread worker = new Thread(this::run, "led-commands");
    private LedState state = new LedState();
    private Batch next = new Batch();
    private boolean closed;

    CommandQueue(Link link, Strip strip, Listener listener, long spacingMillis) {
        this.link = link;
        this.strip = strip;
        this.listener = listener;
        this.spacingMillis = spacingMillis;
        worker.start();
    }
    synchronized Batch submit(LedState change) throws IOException {
        if (closed)
            throw new IOException("The LED service is stopped");
        next.change.merge(change);
        notifyAll();
        return next;
    }
    synchronized LedState state() { return state.copy(); }
    /** For another strip, about which nothing is known yet. */
    synchronized void forget() { state = new LedState(); }
    @Override
    public void close() {
        synchronized (this) {
            closed = true;
            next.finish(new IOException("The LED service is stopped"));
        }
        worker.interrupt();
    }

    private synchronized Batch take() throws InterruptedException {
        while (next.change.isEmpty())
            wait();
        Batch batch = next;
        next = new Batch();
        return batch;
    }
    private void run() {
        try {
            while (true) {
                Batch batch = take();
                IOException error = null;
                try {
                    LedProtocol.Family family = strip.family();
                    if (family == null)
                        throw new LedController.NotConnected();
                    LedState change = batch.change.resolvedAgainst(state());
                    for (byte[] command : change.commands(family)) {
                        link.write(command);
                        Thread.sleep(spacingMillis);
                    }
                    LedState snapshot;
                    synchronized (this) {
                        state.merge(change);
                        snapshot = state.copy();
                    }
                    listener.stateChanged(snapshot);
                } catch (IOException e) {
                    error = e;
                } catch (InterruptedException e) {
                    batch.finish(new IOException("The LED service is stopped"));
                    throw e;
                }
                batch.finish(error);
            }
        } catch (InterruptedException stopped) {
            Thread.currentThread().interrupt();
        }
    }
}
