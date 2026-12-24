#pragma once
#include "ApiServer.h"
#include "StripSearch.h"
#include "third_party/qrcodegen.hpp"
#include <wx/clipbrd.h>
#include <wx/dcmemory.h>
#include <wx/listctrl.h>
#include <wx/wx.h>

inline wxString ws(const std::string &s) { return wxString::FromUTF8(s); }
inline std::string utf(const wxString &s) { return s.utf8_string(); }
template <class... Args> wxString wtr(const Args &...args) { return ws(tr(args...)); }

inline void inform(wxWindow *parent, const wxString &text, long icon = wxICON_INFORMATION) {
    wxMessageDialog dialog(parent, text, "LED Bridge Client", wxOK | icon);
    dialog.SetOKLabel(wtr("OK"));
    dialog.ShowModal();
}
inline bool ask(wxWindow *parent, const wxString &text, const wxString &yes, const wxString &no) {
    wxMessageDialog dialog(parent, text, "LED Bridge Client", wxYES_NO | wxICON_QUESTION);
    dialog.SetYesNoLabels(yes, no);
    return dialog.ShowModal() == wxID_YES;
}

/// wxWidgets would label these buttons in English.
inline wxSizer *buttons(wxDialog &dialog, const wxString &ok, const wxString &cancel) {
    auto row = new wxBoxSizer(wxHORIZONTAL);
    if (!ok.empty()) {
        auto b = new wxButton(&dialog, wxID_OK, ok);
        b->SetDefault();
        row->Add(b, 0, wxRIGHT, dialog.FromDIP(8));
    }
    row->Add(new wxButton(&dialog, wxID_CANCEL, cancel));
    return row;
}
inline wxStaticText *paragraph(wxWindow &parent, const wxString &text, int width = 420) {
    auto label = new wxStaticText(&parent, wxID_ANY, text);
    label->Wrap(parent.FromDIP(width));
    return label;
}

/// Lists the LED controllers nearby. The rows never move, so nothing jumps under the mouse.
class StripDialog : public wxDialog {
    struct Row {
        std::string name;
        int signal;
    };
    std::vector<Row> rows;
    std::string current;
    wxListView *list;
    wxStaticText *status;
    wxTextCtrl *passwordField;
    wxButton *ok;
    std::unique_ptr<StripSearch> search;

    std::string selectedName() const {
        long i = list->GetFirstSelected();
        return i < 0 || i >= (long)rows.size() ? "" : rows[i].name;
    }
    wxString detail(const Row &row) const {
        if (!protocol::family(row.name))
            return wtr("Not supported");
        if (row.name == current && !row.signal)
            return wtr("Current strip");
        return row.signal > -65   ? wtr("Strong signal")
               : row.signal > -80 ? wtr("Medium signal")
                                  : wtr("Weak signal");
    }
    void add(const std::string &name, int signal) {
        status->SetLabel(wtr("Searching..."));
        size_t i = 0;
        while (i < rows.size() && rows[i].name != name)
            i++;
        if (i == rows.size()) {
            rows.push_back({name, signal});
            list->InsertItem((long)i, ws(name));
            if (!protocol::family(name))
                list->SetItemTextColour((long)i,
                                        wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
        }
        rows[i].signal = signal;
        auto text = detail(rows[i]);
        if (list->GetItemText((long)i, 1) != text)
            list->SetItem((long)i, 1, text);
    }
    void selectionChanged() { ok->Enable(protocol::family(selectedName()) != nullptr); }
    void accept() {
        if (!protocol::family(selectedName()))
            return;
        if (!protocol::validPassword(password())) {
            inform(this, wtr("The password must be 8 hex digits."), wxICON_WARNING);
            return;
        }
        EndModal(wxID_OK);
    }

  public:
    StripDialog(wxWindow *parent, const std::string &currentName, const std::string &password)
        : wxDialog(parent, wxID_ANY, wtr("Choose LED strip"), wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
          current(currentName) {
        const int side = FromDIP(12);
        auto box = new wxBoxSizer(wxVERTICAL);
        box->Add(
            paragraph(*this, wtr("Devices nearby whose name starts with LED. If yours is "
                                 "missing, close other apps connected to it and move closer.")),
            0, wxALL, side);
        list = new wxListView(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(420, 200)),
                              wxLC_REPORT | wxLC_SINGLE_SEL);
        list->AppendColumn(wtr("Name"), wxLIST_FORMAT_LEFT, FromDIP(230));
        list->AppendColumn(wtr("Signal"), wxLIST_FORMAT_LEFT, FromDIP(160));
        box->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, side);
        status = new wxStaticText(this, wxID_ANY, wtr("Searching..."));
        box->Add(status, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, side);
        auto row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(this, wxID_ANY, wtr("Password (most strips use A1234567)")), 0,
                 wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
        passwordField = new wxTextCtrl(this, wxID_ANY, ws(password));
        row->Add(passwordField, 1);
        box->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, side);
        box->Add(buttons(*this, wtr("Use this strip"), wtr("Cancel")), 0, wxALL | wxALIGN_RIGHT,
                 side);
        ok = (wxButton *)FindWindow(wxID_OK);
        SetSizerAndFit(box);
        CentreOnParent();

        if (!current.empty()) { // While something is connected to it, the search cannot see it.
            add(current, 0);
            list->Select(0);
        }
        selectionChanged();
        list->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent &) { selectionChanged(); });
        list->Bind(wxEVT_LIST_ITEM_DESELECTED, [this](wxListEvent &) { selectionChanged(); });
        list->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent &) { accept(); });
        Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { accept(); }, wxID_OK);
        search = std::make_unique<StripSearch>(
            [this](const std::string &name, int signal) {
                CallAfter([this, name, signal] { add(name, signal); });
            },
            [this](const std::string &problem) {
                CallAfter([this, problem] { status->SetLabel(ws(problem)); });
            });
    }
    ~StripDialog() override { search.reset(); }
    std::string name() const { return selectedName(); }
    std::string password() const { return utf(passwordField->GetValue().Trim().Trim(false)); }
};

/// Shows the QR that the phone scans to allow this PC.
class PairDialog : public wxDialog {
  public:
    PairDialog(wxWindow *parent, const std::string &text)
        : wxDialog(parent, wxID_ANY, wtr("Pair phone")) {
        auto code = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        int scale = FromDIP(5), border = 4, n = code.getSize(), side = (n + border * 2) * scale;
        wxBitmap bitmap(side, side);
        {
            wxMemoryDC dc(bitmap);
            dc.SetBackground(*wxWHITE_BRUSH);
            dc.Clear();
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(*wxBLACK_BRUSH);
            for (int y = 0; y < n; y++)
                for (int x = 0; x < n; x++)
                    if (code.getModule(x, y))
                        dc.DrawRectangle((x + border) * scale, (y + border) * scale, scale, scale);
        }
        auto box = new wxBoxSizer(wxVERTICAL);
        box->Add(paragraph(*this, wtr("In LED Bridge on your phone, tap \"Pair a computer\" and "
                                      "scan this code. This window closes once the phone is "
                                      "connected. Keep the code private.")),
                 0, wxALL, FromDIP(12));
        box->Add(new wxStaticBitmap(this, wxID_ANY, bitmap), 0, wxLEFT | wxRIGHT | wxALIGN_CENTER,
                 FromDIP(12));
        box->Add(buttons(*this, "", wtr("Cancel")), 0, wxALL | wxALIGN_RIGHT, FromDIP(12));
        SetSizerAndFit(box);
        CentreOnParent();
    }
};

/// Switches this PC's own API on or off and manages who may use it.
class ApiDialog : public wxDialog {
    Settings &settings;
    std::unique_ptr<ApiServer> &server;
    std::function<void(bool)> toggle;
    wxCheckBox *enabled;
    wxStaticText *address;
    wxListBox *list;
    wxButton *create, *remove;
    std::vector<ApiClient> clients;
    wxTimer timer;

    void refresh() {
        clients = settings.apiClients();
        list->Clear();
        for (auto &c : clients)
            list->Append(ws(c.name));
        remove->Enable(false);
        showAddress();
    }
    void showAddress() {
        auto problem = server ? server->problem() : "";
        auto text = !server           ? wtr("The API is off. This PC accepts no connections.")
                    : problem.empty() ? wtr("The API runs at %1", server->address())
                                      : ws(problem);
        if (address->GetLabel() != text)
            address->SetLabel(text);
        create->Enable(server != nullptr);
    }
    std::string askName() {
        wxDialog dialog(this, wxID_ANY, wtr("Create API token"));
        auto box = new wxBoxSizer(wxVERTICAL);
        box->Add(new wxStaticText(&dialog, wxID_ANY, wtr("Name of the device or script")), 0,
                 wxLEFT | wxRIGHT | wxTOP, FromDIP(12));
        auto input =
            new wxTextCtrl(&dialog, wxID_ANY, "", wxDefaultPosition, FromDIP(wxSize(300, -1)));
        input->SetMaxLength(64);
        box->Add(input, 0, wxEXPAND | wxALL, FromDIP(12));
        box->Add(buttons(dialog, wtr("Create"), wtr("Cancel")), 0,
                 wxLEFT | wxRIGHT | wxBOTTOM | wxALIGN_RIGHT, FromDIP(12));
        dialog.SetSizerAndFit(box);
        dialog.CentreOnParent();
        input->SetFocus();
        if (dialog.ShowModal() != wxID_OK)
            return "";
        auto name = input->GetValue().Trim().Trim(false);
        return utf(name.empty() ? wtr("API token") : name);
    }
    void createToken() {
        auto name = askName();
        if (name.empty() || !server)
            return;
        auto command = ws(server->example(settings.addApiClient(name)));
        refresh();
        wxDialog dialog(this, wxID_ANY, wtr("Copy this now"));
        auto box = new wxBoxSizer(wxVERTICAL);
        box->Add(paragraph(dialog,
                           wtr("The token is shown only once. This command turns the "
                               "light on:"),
                           520),
                 0, wxALL, FromDIP(12));
        box->Add(new wxTextCtrl(&dialog, wxID_ANY, command, wxDefaultPosition,
                                FromDIP(wxSize(540, 110)), wxTE_MULTILINE | wxTE_READONLY),
                 0, wxLEFT | wxRIGHT, FromDIP(12));
        box->Add(paragraph(dialog, wtr("Certificate SHA-256: %1", server->fingerprint()), 520), 0,
                 wxALL, FromDIP(12));
        box->Add(buttons(dialog, wtr("Copy command"), wtr("Close")), 0,
                 wxLEFT | wxRIGHT | wxBOTTOM | wxALIGN_RIGHT, FromDIP(12));
        dialog.SetSizerAndFit(box);
        dialog.CentreOnParent();
        if (dialog.ShowModal() == wxID_OK && wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(command));
            wxTheClipboard->Close();
        }
    }
    void removeSelected() {
        int i = list->GetSelection();
        if (i < 0 || !ask(this, wtr("Stop %1 from controlling the light?", clients[i].name),
                          wtr("Remove"), wtr("Cancel")))
            return;
        settings.removeApiClient(clients[i].id);
        if (server)
            server->dropClients();
        refresh();
    }

  public:
    ApiDialog(wxWindow *parent, Settings &s, std::unique_ptr<ApiServer> &api,
              std::function<void(bool)> switchApi)
        : wxDialog(parent, wxID_ANY, wtr("API for other devices")), settings(s), server(api),
          toggle(std::move(switchApi)) {
        const int side = FromDIP(12);
        auto box = new wxBoxSizer(wxVERTICAL);
        box->Add(paragraph(*this, wtr("Other devices and scripts on your network can control the "
                                      "light through this PC while this program runs. Each one "
                                      "needs a token.")),
                 0, wxALL, side);
        enabled = new wxCheckBox(this, wxID_ANY, wtr("Let other devices use the API"));
        enabled->SetValue(server != nullptr);
        box->Add(enabled, 0, wxLEFT | wxRIGHT, side);
        address = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, FromDIP(wxSize(420, -1)));
        box->Add(address, 0, wxALL, side);
        list = new wxListBox(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(420, 110)));
        list->SetName(wtr("Devices with a token"));
        box->Add(new wxStaticText(this, wxID_ANY, wtr("Devices with a token")), 0, wxLEFT | wxRIGHT,
                 side);
        box->Add(list, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, side);
        auto row = new wxBoxSizer(wxHORIZONTAL);
        create = new wxButton(this, wxID_ANY, wtr("Create API token"));
        remove = new wxButton(this, wxID_ANY, wtr("Remove"));
        row->Add(create, 0, wxRIGHT, FromDIP(8));
        row->Add(remove);
        row->AddStretchSpacer();
        row->Add(new wxButton(this, wxID_CANCEL, wtr("Close")));
        box->Add(row, 0, wxEXPAND | wxALL, side);
        refresh();
        SetSizerAndFit(box);
        CentreOnParent();
        enabled->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent &) {
            try {
                toggle(enabled->GetValue());
            } catch (const std::exception &e) {
                inform(this, ws(e.what()), wxICON_ERROR);
            }
            enabled->SetValue(server != nullptr);
            showAddress();
        });
        create->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { createToken(); });
        remove->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { removeSelected(); });
        list->Bind(wxEVT_LISTBOX,
                   [this](wxCommandEvent &) { remove->Enable(list->GetSelection() >= 0); });
        Bind(wxEVT_TIMER, [this](wxTimerEvent &) { showAddress(); });
        timer.SetOwner(this);
        timer.Start(1000);
    }
};
