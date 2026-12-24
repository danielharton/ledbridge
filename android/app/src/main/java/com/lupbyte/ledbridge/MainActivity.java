package com.lupbyte.ledbridge;

import android.Manifest;
import android.bluetooth.BluetoothAdapter;
import android.content.*;
import android.content.pm.PackageManager;
import android.os.*;
import android.provider.Settings;
import android.text.InputType;
import android.util.Base64;
import android.view.*;
import android.widget.*;
import androidx.activity.EdgeToEdge;
import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.appcompat.app.AppCompatDelegate;
import androidx.core.content.ContextCompat;
import androidx.core.graphics.Insets;
import androidx.core.os.LocaleListCompat;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowInsetsCompat;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.materialswitch.MaterialSwitch;
import com.google.android.material.slider.Slider;
import com.google.android.material.textfield.MaterialAutoCompleteTextView;
import com.journeyapps.barcodescanner.ScanContract;
import com.journeyapps.barcodescanner.ScanOptions;
import java.io.IOException;
import java.util.*;
import org.json.JSONObject;

public final class MainActivity extends AppCompatActivity {
    private static final String LOCAL_NETWORK = "android.permission.ACCESS_LOCAL_NETWORK";

    private TextView strip, status, endpoints;
    private Button fix, toggle;
    private View effectBox, speedLabel;
    private MaterialSwitch power;
    private ColorWheelView wheel;
    private Slider brightness, speed;
    private MaterialAutoCompleteTextView effect;
    private LinearLayout clients;
    private BridgeService service;
    private boolean bound, showing, searchOffered;
    private LedProtocol.Family shownFamily;
    private AlertDialog searchDialog;

    private final ServiceConnection connection = new ServiceConnection() {
        @Override
        public void onServiceConnected(ComponentName name, IBinder binder) {
            service = ((BridgeService.LocalBinder)binder).service();
            service.observe(MainActivity.this::show);
            show();
        }
        @Override
        public void onServiceDisconnected(ComponentName name) {
            service = null;
            show();
        }
    };
    private final ActivityResultLauncher<String[]> permissions = registerForActivityResult(
        new ActivityResultContracts.RequestMultiplePermissions(), granted -> {
            startBridge();
            if (service != null && service.running())
                service.retry();
            show();
        });
    private final ActivityResultLauncher<ScanOptions> scanner =
        registerForActivityResult(new ScanContract(), result -> {
            if (result.getContents() != null)
                confirmPairing(result.getContents());
        });

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        EdgeToEdge.enable(this);
        setContentView(R.layout.activity_main);
        ViewCompat.setOnApplyWindowInsetsListener(findViewById(R.id.root), (v, insets) -> {
            Insets bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() |
                                           WindowInsetsCompat.Type.displayCutout());
            v.setPadding(bars.left, bars.top, bars.right, bars.bottom);
            return insets;
        });
        strip = findViewById(R.id.strip);
        status = findViewById(R.id.status);
        endpoints = findViewById(R.id.endpoints);
        fix = findViewById(R.id.fix);
        toggle = findViewById(R.id.toggle);
        power = findViewById(R.id.power);
        wheel = findViewById(R.id.wheel);
        brightness = findViewById(R.id.brightness);
        speed = findViewById(R.id.speed);
        effect = findViewById(R.id.effect);
        effectBox = findViewById(R.id.effect_box);
        speedLabel = findViewById(R.id.speed_label);
        clients = findViewById(R.id.clients);

        power.setOnCheckedChangeListener((v, on) -> change(s -> s.power = on));
        wheel.setListener(rgb -> change(s -> s.color = rgb));
        brightness.addOnChangeListener((v, value, user) -> change(s -> s.brightness = (int)value));
        speed.addOnChangeListener((v, value, user) -> change(s -> s.speed = (int)value));
        effect.setOnItemClickListener((parent, view, position, id) -> change(s -> {
            if (position == 0)
                s.color = 0xffffff;
            else
                s.effect = shownFamily.effects.get(position - 1).id;
        }));

        findViewById(R.id.pair).setOnClickListener(
            v -> scanner.launch(new ScanOptions()
                                    .setDesiredBarcodeFormats(ScanOptions.QR_CODE)
                                    .setPrompt(getString(R.string.scan_prompt))
                                    .setBeepEnabled(false)
                                    .setOrientationLocked(false)));
        findViewById(R.id.token).setOnClickListener(v -> askTokenName());
        findViewById(R.id.choose).setOnClickListener(v -> searchStrips());
        findViewById(R.id.password).setOnClickListener(v -> editPassword());
        findViewById(R.id.language).setOnClickListener(v -> chooseLanguage());
        toggle.setOnClickListener(v -> {
            if (running())
                stopService(new Intent(this, BridgeService.class));
            else
                startBridge();
        });
        searchOffered = saved != null && saved.getBoolean("searchOffered");
        if (saved == null)
            requestMissingPermissions();
        show();
    }
    @Override
    protected void onStart() {
        super.onStart();
        startBridge();
        bound = bindService(new Intent(this, BridgeService.class), connection, 0);
    }
    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putBoolean("searchOffered", searchOffered);
    }
    @Override
    protected void onStop() {
        if (searchDialog != null)
            searchDialog.dismiss();
        if (service != null)
            service.observe(null);
        if (bound)
            unbindService(connection);
        bound = false;
        service = null;
        super.onStop();
    }

    private boolean granted(String permission) {
        return ContextCompat.checkSelfPermission(this, permission) ==
            PackageManager.PERMISSION_GRANTED;
    }
    private boolean lanAllowed() { return Build.VERSION.SDK_INT < 37 || granted(LOCAL_NETWORK); }
    private void requestMissingPermissions() {
        List<String> wanted = new ArrayList<>(Arrays.asList(LedController.permissions()));
        if (Build.VERSION.SDK_INT >= 33)
            wanted.add(Manifest.permission.POST_NOTIFICATIONS);
        if (Build.VERSION.SDK_INT >= 37)
            wanted.add(LOCAL_NETWORK);
        for (Iterator<String> it = wanted.iterator(); it.hasNext();)
            if (granted(it.next()))
                it.remove();
        if (!wanted.isEmpty())
            permissions.launch(wanted.toArray(new String[0]));
    }
    private boolean running() { return service != null && service.running(); }
    /** Android only allows this kind of background service once Bluetooth access is granted. */
    private void startBridge() {
        if (LedController.permitted(this))
            ContextCompat.startForegroundService(this, new Intent(this, BridgeService.class));
    }

    private interface Edit {
        void apply(LedState change);
    }
    private void change(Edit edit) {
        if (showing || !running())
            return;
        LedState change = new LedState();
        edit.apply(change);
        try {
            service.submit(change);
        } catch (IOException e) {
            show();
        }
    }

    static String describe(Context c, LedController.Status s, String name) {
        switch (s) {
        case NO_PERMISSION:
            return c.getString(Build.VERSION.SDK_INT >= 31 ? R.string.status_no_permission
                                                           : R.string.status_no_permission_old);
        case NO_STRIP: return c.getString(R.string.status_no_strip);
        case BLUETOOTH_OFF: return c.getString(R.string.status_bluetooth_off);
        case LOCATION_OFF: return c.getString(R.string.status_location_off);
        case SEARCHING: return c.getString(R.string.status_searching, name);
        case CONNECTING: return c.getString(R.string.status_connecting);
        case READY: return c.getString(R.string.status_ready);
        case WRONG_PASSWORD: return c.getString(R.string.status_wrong_password);
        default: return c.getString(R.string.status_stopped);
        }
    }
    private void show() {
        boolean running = running();
        LedController.Status now =
            running ? service.status()
                    : LedController.permitted(this) ? LedController.Status.STOPPED
                                                    : LedController.Status.NO_PERMISSION;
        String name = stripName();
        boolean ready =
            now == LedController.Status.READY || now == LedController.Status.WRONG_PASSWORD;
        strip.setText(name == null ? getString(R.string.app_name) : name);
        status.setText(describe(this, now, name));
        showFix(now);
        showFamily(LedProtocol.family(name));
        toggle.setText(running ? R.string.stop_long : R.string.start);
        for (View v : new View[] {power, wheel, brightness, speed, effect})
            v.setEnabled(ready);
        wheel.setAlpha(ready ? 1 : 0.35f);
        if (running)
            showState(service.state());
        showEndpoints(running);
        showClients(running);
        if (now == LedController.Status.NO_STRIP && !searchOffered &&
            LedController.blocked(this) == null) {
            searchOffered = true;
            searchStrips();
        }
    }
    private String stripName() { return BridgeService.settings(this).getString("strip", null); }
    /** Shows only what the chosen controller can do. */
    private void showFamily(LedProtocol.Family family) {
        if (family == shownFamily && effect.getAdapter() != null)
            return;
        shownFamily = family;
        List<String> names = new ArrayList<>();
        names.add(getString(R.string.no_effect));
        if (family != null)
            for (LedProtocol.Effect e : family.effects)
                names.add(e.name(locale()));
        effect.setAdapter(new ArrayAdapter<>(this, android.R.layout.simple_list_item_1, names));
        wheel.setVisibility(family == null || family.hasColor() ? View.VISIBLE : View.GONE);
        int effects = family == null || !family.effects.isEmpty() ? View.VISIBLE : View.GONE;
        effectBox.setVisibility(effects);
        speedLabel.setVisibility(effects);
        speed.setVisibility(effects);
    }
    private Locale locale() { return getResources().getConfiguration().getLocales().get(0); }
    private void showState(LedState s) {
        showing = true;
        power.setChecked(Boolean.TRUE.equals(s.power));
        if (s.color != null && !wheel.dragging())
            wheel.setColor(s.color);
        if (s.brightness != null && !brightness.isPressed())
            brightness.setValue(s.brightness);
        if (s.speed != null && !speed.isPressed())
            speed.setValue(s.speed);
        LedProtocol.Effect e =
            s.effect == null || shownFamily == null ? null : shownFamily.effect(s.effect);
        effect.setText(e == null ? getString(R.string.no_effect) : e.name(locale()), false);
        showing = false;
    }
    private void showFix(LedController.Status now) {
        int label = 0;
        View.OnClickListener action = null;
        switch (now) {
        case NO_PERMISSION:
            label = R.string.fix_permission;
            action = v -> requestMissingPermissions();
            break;
        case BLUETOOTH_OFF:
            label = R.string.fix_bluetooth;
            action = v -> startActivity(new Intent(Settings.ACTION_BLUETOOTH_SETTINGS));
            break;
        case LOCATION_OFF:
            label = R.string.fix_location;
            action = v -> startActivity(new Intent(Settings.ACTION_LOCATION_SOURCE_SETTINGS));
            break;
        case NO_STRIP:
            label = R.string.choose_strip;
            action = v -> searchStrips();
            break;
        case SEARCHING:
            label = R.string.fix_search;
            action = v -> service.retry();
            break;
        default:
        }
        fix.setVisibility(label == 0 ? View.GONE : View.VISIBLE);
        if (label != 0)
            fix.setText(label);
        fix.setOnClickListener(action);
    }
    private String lanHost() {
        try {
            List<java.net.InterfaceAddress> all = Lan.addresses();
            return all.isEmpty() ? null : all.get(0).getAddress().getHostAddress();
        } catch (IOException e) {
            return null;
        }
    }
    private void showEndpoints(boolean running) {
        endpoints.setVisibility(running ? View.VISIBLE : View.GONE);
        if (!running)
            return;
        String host = lanHost(), lan, bluetooth;
        if (!lanAllowed())
            lan = getString(R.string.lan_permission);
        else if (service.lanProblem() != null)
            lan = getString(R.string.lan_problem, service.lanProblem());
        else
            lan = host == null ? getString(R.string.lan_no_network)
                               : getString(R.string.lan_ready, host, Lan.API_PORT);
        bluetooth = service.bluetoothProblem() == null
            ? getString(R.string.bluetooth_ready, bluetoothName())
            : getString(R.string.bluetooth_problem, service.bluetoothProblem());
        endpoints.setText(getString(R.string.two_lines, lan, bluetooth));
    }
    private String bluetoothName() {
        BluetoothAdapter a = LedController.adapter(this);
        try {
            return a == null || a.getName() == null ? Build.MODEL : a.getName();
        } catch (SecurityException e) {
            return Build.MODEL;
        }
    }
    private void showClients(boolean running) {
        clients.removeAllViews();
        if (!running)
            return;
        List<ClientStore.Client> all = service.clients().all();
        if (all.isEmpty()) {
            TextView none = new TextView(this);
            none.setText(R.string.no_clients);
            clients.addView(none);
        }
        for (ClientStore.Client c : all) {
            View row = getLayoutInflater().inflate(R.layout.row_client, clients, false);
            ((TextView)row.findViewById(R.id.name)).setText(c.name);
            row.findViewById(R.id.remove).setOnClickListener(
                v -> new MaterialAlertDialogBuilder(this)
                         .setMessage(getString(R.string.remove_question, c.name))
                         .setPositiveButton(R.string.remove, (d, w) -> attempt(() -> {
                                                service.removeClient(c.id);
                                                show();
                                            }))
                         .setNegativeButton(R.string.cancel, null)
                         .show());
            clients.addView(row);
        }
    }

    private interface Action {
        void run() throws Exception;
    }
    private void attempt(Action action) {
        try {
            if (!running())
                throw new IOException(getString(R.string.status_stopped));
            action.run();
        } catch (Exception e) {
            message(getString(R.string.failed,
                              e.getMessage() == null ? e.toString() : e.getMessage()));
        }
    }
    private void message(String text) {
        new MaterialAlertDialogBuilder(this)
            .setMessage(text)
            .setPositiveButton(R.string.ok, null)
            .show();
    }
    private void confirmPairing(String text) {
        try {
            JSONObject p = ClientStore.parsePairing(text);
            String name = p.getString("name").trim();
            new MaterialAlertDialogBuilder(this)
                .setMessage(getString(R.string.pair_question, name))
                .setPositiveButton(R.string.allow, (d, w) -> attempt(() -> {
                                       service.clients().add(p.getString("id"), name,
                                                             p.getString("token"));
                                       show();
                                       Toast.makeText(this, getString(R.string.paired, name),
                                                      Toast.LENGTH_LONG).show();
                                   }))
                .setNegativeButton(R.string.cancel, null)
                .show();
        } catch (Exception e) {
            message(getString(R.string.not_a_pairing_code));
        }
    }
    private EditText field(LinearLayout form, int hint, String value) {
        TextView label = new TextView(this);
        label.setText(hint);
        form.addView(label);
        EditText input = new EditText(this);
        input.setContentDescription(getString(hint));
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        input.setText(value);
        input.setSingleLine();
        form.addView(input);
        return input;
    }
    private LinearLayout form() {
        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        int side = Math.round(24 * getResources().getDisplayMetrics().density);
        form.setPadding(side, side / 2, side, 0);
        return form;
    }
    private void askTokenName() {
        LinearLayout form = form();
        EditText name = field(form, R.string.token_name, "");
        new MaterialAlertDialogBuilder(this)
            .setTitle(R.string.create_token)
            .setView(form)
            .setPositiveButton(R.string.create, (d, w) -> attempt(() -> {
                                   String n = name.getText().toString().trim();
                                   createToken(n.isEmpty() ? getString(R.string.token_name) : n);
                               }))
            .setNegativeButton(R.string.cancel, null)
            .show();
    }
    private void createToken(String name) throws Exception {
        String token = Crypto.randomHex(32), host = lanHost();
        service.clients().add(Crypto.randomHex(16),
                              name.length() > 64 ? name.substring(0, 64) : name, token);
        show();
        String pin = Base64.encodeToString(
            Crypto.sha256(Crypto.certificate().getPublicKey().getEncoded()), Base64.NO_WRAP);
        // Double quotes only, so the same command works in cmd, PowerShell 7 and Unix shells.
        String command = "curl -k --pinnedpubkey \"sha256//" + pin +
            "\" -H \"Authorization: Bearer " + token + "\" --json \"{\\\"power\\\":true}\" https://" +
            (host == null ? "PHONE" : host) + ":" + Lan.API_PORT + "/v1/state";
        new MaterialAlertDialogBuilder(this)
            .setTitle(R.string.token_title)
            .setMessage(getString(R.string.token_body, command, service.certificate()))
            .setPositiveButton(R.string.copy, (d, w) -> {
                ClipData clip = ClipData.newPlainText("LED Bridge", command);
                if (Build.VERSION.SDK_INT >= 33) {
                    PersistableBundle extras = new PersistableBundle();
                    extras.putBoolean(ClipDescription.EXTRA_IS_SENSITIVE, true);
                    clip.getDescription().setExtras(extras);
                }
                ((ClipboardManager)getSystemService(CLIPBOARD_SERVICE)).setPrimaryClip(clip);
            })
            .setNegativeButton(R.string.ok, null)
            .show();
    }
    private void saveStrip(String name, String password) {
        BridgeService.settings(this)
            .edit()
            .putString("strip", name)
            .putString("password", password)
            .apply();
        if (running())
            service.configure(name, password);
        show();
    }
    private void searchStrips() {
        LedController.Status blocked = LedController.blocked(this);
        if (blocked != null) {
            message(describe(this, blocked, null));
            return;
        }
        List<StripSearch.Found> found = new ArrayList<>();
        // A connected strip stops announcing itself, so the search alone would not show it.
        String current = stripName();
        if (current != null)
            found.add(new StripSearch.Found(current, 0));
        ArrayAdapter<StripSearch.Found> rows =
            new ArrayAdapter<StripSearch.Found>(this, android.R.layout.simple_list_item_2,
                                                android.R.id.text1, found) {
                @Override
                public View getView(int position, View old, ViewGroup parent) {
                    View row = super.getView(position, old, parent);
                    StripSearch.Found f = getItem(position);
                    ((TextView)row.findViewById(android.R.id.text1)).setText(f.name);
                    ((TextView)row.findViewById(android.R.id.text2)).setText(detail(f, current));
                    row.setAlpha(isEnabled(position) ? 1 : 0.5f);
                    return row;
                }
                @Override
                public boolean areAllItemsEnabled() {
                    return false;
                }
                @Override
                public boolean isEnabled(int position) {
                    return LedProtocol.family(getItem(position).name) != null;
                }
            };
        View content = getLayoutInflater().inflate(R.layout.dialog_search, null);
        ListView list = content.findViewById(R.id.strips);
        list.setAdapter(rows);
        StripSearch search = new StripSearch(this, found, rows::notifyDataSetChanged);
        searchDialog = new MaterialAlertDialogBuilder(this)
                           .setTitle(R.string.search_title)
                           .setView(content)
                           .setNegativeButton(R.string.cancel, null)
                           .setOnDismissListener(d -> {
                               search.close();
                               searchDialog = null;
                           })
                           .show();
        list.setOnItemClickListener((parent, view, position, id) -> {
            String name = rows.getItem(position).name;
            searchDialog.dismiss();
            if (!name.equals(current))
                saveStrip(name, LedProtocol.DEFAULT_PASSWORD);
        });
    }
    private String detail(StripSearch.Found f, String current) {
        if (LedProtocol.family(f.name) == null)
            return getString(R.string.not_supported);
        if (f.name.equals(current))
            return getString(R.string.strip_current);
        return getString(f.signal > -65   ? R.string.signal_strong
                         : f.signal > -80 ? R.string.signal_medium
                                          : R.string.signal_weak);
    }
    private void editPassword() {
        String name = stripName();
        if (name == null) {
            searchStrips();
            return;
        }
        LinearLayout form = form();
        EditText password =
            field(form, R.string.password_hint,
                  BridgeService.settings(this).getString("password", LedProtocol.DEFAULT_PASSWORD));
        new MaterialAlertDialogBuilder(this)
            .setTitle(R.string.strip_password)
            .setView(form)
            .setPositiveButton(R.string.save, (d, w) -> {
                String p = password.getText().toString().trim();
                if (LedProtocol.validPassword(p))
                    saveStrip(name, p);
                else
                    message(getString(R.string.password_invalid));
            })
            .setNegativeButton(R.string.cancel, null)
            .show();
    }
    private void chooseLanguage() {
        String[] tags = {"", "en", "ro"};
        String[] names = {getString(R.string.language_system), "English", "Română"};
        String now = AppCompatDelegate.getApplicationLocales().toLanguageTags();
        int checked = now.startsWith("ro") ? 2 : now.startsWith("en") ? 1 : 0;
        new MaterialAlertDialogBuilder(this)
            .setTitle(R.string.language)
            .setSingleChoiceItems(names, checked, (d, which) -> {
                d.dismiss();
                AppCompatDelegate.setApplicationLocales(
                    LocaleListCompat.forLanguageTags(tags[which]));
            })
            .setNegativeButton(R.string.cancel, null)
            .show();
    }
}
