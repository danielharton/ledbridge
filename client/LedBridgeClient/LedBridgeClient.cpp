#include "Bridge.h"
#include "ColourWheel.h"
#include "Dialogs.h"
#include <wx/cmdline.h>
#include <wx/snglinst.h>
#include <wx/stdpaths.h>
#ifdef _WIN32
#include <shellapi.h>
#else
#include <gtk/gtk.h>
#endif

#ifndef _WIN32
/// Desktops find the name and icon of a window through this, the name of the .desktop file.
static constexpr const char *APP_ID = "com.lupbyte.ledbridge";
#endif

class MainFrame : public wxFrame {
    Settings &settings;
    std::function<void()> restart;
    wxStaticText *status;
    wxButton *on, *off, *apiButton;
    ColourWheel *wheel;
    wxSlider *brightness, *speed;
    wxChoice *effect, *connection;
    std::vector<wxWindow *> colourControls;
    wxDialog *pairing = nullptr;
    const protocol::Family *family = nullptr;
    bool byPhone = false, ready = false;
    wxLongLong lastEdit = 0;
    std::unique_ptr<Bridge> bridge;
    std::unique_ptr<ApiServer> api;

    struct Way {
        const char *mode, *label;
    };
    static constexpr Way WAYS[] = {{"auto", "Automatic"},
                                   {"lan", "Phone, over LAN"},
                                   {"bluetooth", "Phone, over Bluetooth"},
                                   {"strip", "Strip, directly"}};
    struct Language {
        const char *code, *label;
    };
    static constexpr Language LANGUAGES[] = {
        {"", "Same as the system"}, {"en", "English"}, {"ro", "Română"}};

    void send(const Json &change) {
        lastEdit = wxGetLocalTimeMillis();
        bridge->set(change);
    }
    void sendColour(const wxColour &c) {
        effect->SetSelection(0);
        send({{"color", utf(c.GetAsString(wxC2S_HTML_SYNTAX))}});
    }
    /// Offers only what the strip in use can do.
    void showFamily(const protocol::Family *now) {
        if (now == family)
            return;
        family = now;
        effect->Clear();
        effect->Append(wtr("None (solid color)"));
        for (auto &e : family->effects)
            effect->Append(ws(e.name()));
        effect->SetSelection(0);
    }
    void enableControls() {
        bool colour = ready && family->hasColor(), effects = ready && !family->effects.empty();
        for (wxWindow *w : std::initializer_list<wxWindow *>{on, off, brightness})
            w->Enable(ready);
        for (auto w : colourControls)
            w->Enable(colour);
        effect->Enable(effects);
        speed->Enable(effects);
    }
    void show(const Snapshot &s) {
        auto text = ws(s.status);
        if (status->GetLabel() != text) {
            status->SetLabel(text);
            status->Wrap(GetClientSize().x - FromDIP(24));
            Layout();
        }
        byPhone = s.byPhone;
        if (pairing && byPhone)
            pairing->EndModal(wxID_OK);
        auto name = s.state.value("strip", Json());
        auto now = name.is_string() ? protocol::family(name) : nullptr;
        if (now)
            showFamily(now);
        ready = now && s.state.value("connected", false);
        enableControls();
        // Do not let an older answer move what the user is adjusting right now.
        if (!ready || wheel->dragging() || wxGetLocalTimeMillis() - lastEdit < 1000)
            return;
        if (s.state["color"].is_string())
            wheel->set(wxColour(ws(s.state["color"])));
        if (s.state["brightness"].is_number())
            brightness->SetValue(s.state["brightness"]);
        if (s.state["speed"].is_number())
            speed->SetValue(s.state["speed"]);
        int selection = 0;
        if (s.state["effect"].is_number())
            for (size_t i = 0; i < family->effects.size(); i++)
                if (family->effects[i].id == s.state["effect"])
                    selection = (int)i + 1;
        effect->SetSelection(selection);
    }

    void pair() {
        if (byPhone) {
            inform(this, wtr("This PC is already paired and connected. To pair another phone, "
                             "choose Forget phone first."));
            return;
        }
        PairDialog dialog(this, settings.pairingCode());
        pairing = &dialog;
        bridge->pair(true);
        bool paired = dialog.ShowModal() == wxID_OK;
        pairing = nullptr;
        // Someone who pairs a phone wants to use it, so do not go straight back to the strip.
        if (paired && settings.connection() == "strip") {
            settings.connection("auto");
            connection->SetSelection(0);
        }
        bridge->pair(false);
    }
    void chooseStrip() {
        StripDialog dialog(this, settings.stripName(), settings.stripPassword());
        if (dialog.ShowModal() != wxID_OK)
            return;
        settings.strip(dialog.name(), dialog.password());
        bridge->reconnect();
    }
    void chooseConnection() {
        settings.connection(WAYS[connection->GetSelection()].mode);
        bridge->reconnect();
        if (settings.connection() == "strip" && settings.stripName().empty())
            chooseStrip();
        else if (settings.connection() == "bluetooth" && pairedBluetoothPhones().empty())
            explainBluetooth();
    }
    void explainBluetooth() {
        auto text =
            wtr("This PC is not paired with a phone over Bluetooth yet. Open Bluetooth on the "
                "phone so that it is visible, then add it in the PC's Bluetooth settings. This "
                "program finds it by itself afterwards.");
#ifdef _WIN32
        if (ask(this, text, wtr("Open Bluetooth settings"), wtr("Close")))
            ShellExecuteW(nullptr, L"open", L"ms-settings:bluetooth", nullptr, nullptr,
                          SW_SHOWNORMAL);
#else
        inform(this, text); // Every desktop has other settings.
#endif
    }
    void startApi(bool enable) {
        api.reset();
        if (enable)
            api = std::make_unique<ApiServer>(settings, *bridge);
    }
    void labelApi() {
        apiButton->SetLabel(api ? wtr("API for other devices (on)")
                                : wtr("API for other devices (off)"));
    }
    void manageApi() {
        ApiDialog(this, settings, api, [this](bool enable) {
            startApi(enable);
            settings.apiEnabled(enable);
            labelApi();
        }).ShowModal();
    }
    wxStaticText *heading(const char *text) { return new wxStaticText(this, wxID_ANY, wtr(text)); }
    wxButton *button(wxWindow *parent, const char *text, void (MainFrame::*action)()) {
        auto b = new wxButton(parent, wxID_ANY, wtr(text));
        b->Bind(wxEVT_BUTTON, [this, action](wxCommandEvent &) { (this->*action)(); });
        return b;
    }
    void forgetPhone() {
        if (!ask(this, wtr("Forget the paired phone? You will need to scan a new code."),
                 wtr("Forget phone"), wtr("Cancel")))
            return;
        settings.unpair();
        bridge->reconnect();
    }

  public:
    MainFrame(Settings &s, std::function<void()> openAgain)
        : wxFrame(nullptr, wxID_ANY, "LED Bridge Client"), settings(s),
          restart(std::move(openAgain)) {
#ifdef _WIN32
        SetBackgroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE));
        SetIcon(wxICON(appicon));
#endif
        const int gap = FromDIP(8);
        auto outer = new wxBoxSizer(wxVERTICAL);
        // Always leaves room for a message that wraps to a second line.
        status = new wxStaticText(this, wxID_ANY, wtr("Connecting..."), wxDefaultPosition,
                                  wxSize(-1, 2 * GetCharHeight() + FromDIP(4)));
        outer->Add(status, 0, wxEXPAND | wxALL, FromDIP(12));

        auto columns = new wxBoxSizer(wxHORIZONTAL);
        auto left = new wxBoxSizer(wxVERTICAL);
        wheel = new ColourWheel(this, [this](wxColour c) { sendColour(c); });
        colourControls.push_back(wheel);
        left->Add(wheel, 1, wxEXPAND);
        auto swatches = new wxBoxSizer(wxHORIZONTAL);
        for (auto c : {"#ffffff", "#ffb46b", "#ff0000", "#ff7a00", "#ffff00", "#00ff00", "#00ffff",
                       "#0000ff", "#ff00ff"}) {
            auto b = new wxButton(this, wxID_ANY, "", wxDefaultPosition, FromDIP(wxSize(26, 26)),
                                  wxBORDER_SIMPLE);
            b->SetBackgroundColour(wxColour(c));
            b->SetToolTip(c);
            b->Bind(wxEVT_BUTTON, [this, c](wxCommandEvent &) {
                wheel->set(wxColour(c));
                sendColour(wxColour(c));
            });
            swatches->Add(b, 0, wxRIGHT, FromDIP(4));
            colourControls.push_back(b);
        }
        left->Add(swatches, 0, wxTOP | wxALIGN_CENTER, gap);
        columns->Add(left, 1, wxEXPAND | wxRIGHT, FromDIP(16));

        auto right = new wxBoxSizer(wxVERTICAL);
        auto power = new wxBoxSizer(wxHORIZONTAL);
        on = new wxButton(this, wxID_ANY, wtr("Light on"));
        off = new wxButton(this, wxID_ANY, wtr("Light off"));
        on->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { send({{"power", true}}); });
        off->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { send({{"power", false}}); });
        power->Add(on, 1, wxRIGHT, gap);
        power->Add(off, 1);
        right->Add(power, 0, wxEXPAND | wxBOTTOM, FromDIP(16));

        right->Add(heading("Brightness"));
        brightness = new wxSlider(this, wxID_ANY, 100, 0, 100, wxDefaultPosition,
                                  FromDIP(wxSize(260, -1)), wxSL_HORIZONTAL | wxSL_VALUE_LABEL);
        brightness->Bind(wxEVT_SLIDER, [this](wxCommandEvent &) {
            send({{"brightness", brightness->GetValue()}});
        });
        right->Add(brightness, 0, wxEXPAND | wxBOTTOM, gap);

        right->Add(heading("Effect"));
        effect = new wxChoice(this, wxID_ANY);
        effect->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) {
            int i = effect->GetSelection();
            if (i > 0)
                send({{"effect", family->effects[i - 1].id}});
            else {
                wheel->set(*wxWHITE);
                sendColour(*wxWHITE);
            }
        });
        right->Add(effect, 0, wxEXPAND | wxTOP | wxBOTTOM, gap);

        right->Add(heading("Effect speed"));
        speed = new wxSlider(this, wxID_ANY, 50, 0, 100, wxDefaultPosition, wxDefaultSize,
                             wxSL_HORIZONTAL | wxSL_VALUE_LABEL);
        speed->Bind(wxEVT_SLIDER,
                    [this](wxCommandEvent &) { send({{"speed", speed->GetValue()}}); });
        right->Add(speed, 0, wxEXPAND | wxBOTTOM, FromDIP(16));
        right->AddStretchSpacer();

        right->Add(heading("Connect to"));
        connection = new wxChoice(this, wxID_ANY);
        for (auto &way : WAYS) {
            int i = connection->Append(wtr(way.label));
            if (settings.connection() == way.mode)
                connection->SetSelection(i);
        }
        connection->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) { chooseConnection(); });
        right->Add(connection, 0, wxEXPAND | wxTOP | wxBOTTOM, gap);
        right->Add(button(this, "Choose LED strip", &MainFrame::chooseStrip), 0, wxEXPAND);
        auto phoneButtons = new wxBoxSizer(wxHORIZONTAL);
        phoneButtons->Add(button(this, "Pair phone (QR)", &MainFrame::pair), 1, wxRIGHT, gap);
        phoneButtons->Add(button(this, "Forget phone", &MainFrame::forgetPhone), 1);
        right->Add(phoneButtons, 0, wxEXPAND | wxTOP, gap);
        apiButton = button(this, "API for other devices (off)", &MainFrame::manageApi);
        right->Add(apiButton, 0, wxEXPAND | wxTOP, gap);

        auto languageRow = new wxBoxSizer(wxHORIZONTAL);
        languageRow->Add(heading("Language"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
        auto language = new wxChoice(this, wxID_ANY);
        for (auto &l : LANGUAGES) {
            int i = language->Append(wtr(l.label));
            if (settings.language() == l.code)
                language->SetSelection(i);
        }
        language->Bind(wxEVT_CHOICE, [this, language](wxCommandEvent &) {
            settings.language(LANGUAGES[language->GetSelection()].code);
            restart();
        });
        languageRow->Add(language, 1);
        right->Add(languageRow, 0, wxEXPAND | wxTOP, gap);
        columns->Add(right, 0, wxEXPAND);
        outer->Add(columns, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(12));

        auto known = protocol::family(settings.stripName());
        showFamily(known ? known : protocol::family("LEDBLE"));
        enableControls();
        SetSizerAndFit(outer);
        SetMinSize(GetSize());
        Centre();
        bridge = std::make_unique<Bridge>(
            settings, [this](Snapshot s) { CallAfter([this, s] { show(s); }); });
        if (settings.apiEnabled())
            try {
                startApi(true);
            } catch (const std::exception &e) {
                inform(this, ws(e.what()), wxICON_ERROR);
            }
        labelApi();
    }
    /// The first thing a new user needs, unless a phone does it for them.
    void welcome() {
        if (settings.stripName().empty() && settings.phone().is_null() &&
            (settings.connection() == "auto" || settings.connection() == "strip"))
            CallAfter([this] { chooseStrip(); });
    }
    /// Lets go of the strip and the API's port.
    void shutDown() {
        api.reset();
        bridge.reset();
    }
    ~MainFrame() override { shutDown(); }
};

class ClientApp : public wxApp {
    std::unique_ptr<wxSingleInstanceChecker> instance;
    std::unique_ptr<Settings> settings;
    wxString directory;

    void applyLanguage() {
        auto wanted = settings->language();
        text::romanian = wanted.empty() ? systemSpeaksRomanian() : wanted == "ro";
    }
    MainFrame *open() {
        applyLanguage();
        auto frame = new MainFrame(*settings, [this] {
            CallAfter([this] { // Not while the old window still handles the click.
                auto old = (MainFrame *)GetTopWindow();
                old->shutDown();
                auto position = old->GetPosition();
                auto next = open();
                next->SetPosition(position);
                old->Destroy();
            });
        });
        SetTopWindow(frame);
        frame->Show();
        return frame;
    }
    static fs::path defaultDirectory() {
        fs::path program(wxStandardPaths::Get().GetExecutablePath().ToStdWstring());
        if (fs::exists(program.parent_path() / L"portable.txt"))
            return program.parent_path() / L"data";
#ifdef _WIN32
        return fs::path(wxStandardPaths::Get().GetUserLocalDataDir().ToStdWstring());
#else
        return fs::path(g_get_user_config_dir()) / "ledbridge-client";
#endif
    }
#ifndef _WIN32
    static void introduce() {
        g_set_prgname(APP_ID);
        gdk_set_program_class(APP_ID);
        // Not in the usual place if the program was only unpacked.
        fs::path program(wxStandardPaths::Get().GetExecutablePath().ToStdWstring());
        auto icons = program.parent_path().parent_path() / "share/icons";
        gtk_icon_theme_append_search_path(gtk_icon_theme_get_default(), icons.c_str());
        gtk_window_set_default_icon_name(APP_ID);
    }
#endif

  public:
    void OnInitCmdLine(wxCmdLineParser &parser) override {
        wxApp::OnInitCmdLine(parser);
        parser.AddLongOption("data", "Folder for the pairing and settings");
    }
    bool OnCmdLineParsed(wxCmdLineParser &parser) override {
        parser.Found("data", &directory);
        return wxApp::OnCmdLineParsed(parser);
    }
    bool OnInit() override {
        SetAppName("LedBridgeClient");
        if (!wxApp::OnInit())
            return false;
        try {
#ifndef _WIN32
            introduce();
#endif
            text::romanian = systemSpeaksRomanian();
            if (directory.empty()) {
                auto folder = defaultDirectory();
                createFolder(folder);
                instance = std::make_unique<wxSingleInstanceChecker>(
                    "LedBridgeClient-" + wxGetUserId(), wxString(folder.wstring()));
                if (instance->IsAnotherRunning()) {
                    inform(nullptr, wtr("LED Bridge Client is already running."));
                    return false;
                }
            }
            settings = std::make_unique<Settings>(
                directory.empty() ? defaultDirectory() : fs::path(directory.ToStdWstring()));
            open()->welcome();
            return true;
        } catch (const std::exception &e) {
            inform(nullptr, wtr("LED Bridge Client cannot start: %1", e.what()), wxICON_ERROR);
            return false;
        }
    }
};
wxIMPLEMENT_APP(ClientApp);
