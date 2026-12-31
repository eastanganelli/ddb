#include "ui.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <mutex>
#include <thread>

#include "activity.h"
#include "ftxui/component/app.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"

namespace ui = ftxui;
using ui::Element;
using ui::Elements;
using ui::text;
using Clock = std::chrono::steady_clock;

namespace {

constexpr size_t kLogBytes = 64 * 1024, kLogLines = 500, kActivityLines = 200;

struct AppRow {
    std::string id, status;
    bool running;
    bool operator==(const AppRow& o) const { return id == o.id && status == o.status && running == o.running; }
};

// Lo que se dibuja. Lo arma el hilo de trabajo: dibujar nunca espera a un disco ni a una app que tarda en cerrar.
struct Snapshot {
    std::vector<AppRow> apps;
    std::vector<Peer> peers;
    std::string log_app;
    std::vector<std::string> log;
};

// Un emparejamiento en curso. Sobrevive a su ventana hasta que el hilo que atiende el puerto termina.
struct Pairing {
    std::mutex m;
    std::atomic<bool> cancel{false};
    PairOffer offer;
    Clock::time_point end = Clock::now() + std::chrono::seconds(kPairSeconds);
    int fails = 0;
    bool done = false;
    std::string result, error;  // nombre de la computadora emparejada, o por que no se pudo
};

// La salida de una app es texto ajeno: sin secuencias de escape no puede tocar esta terminal.
std::vector<std::string> clean_lines(const std::string& raw) {
    std::vector<std::string> out(1);
    for (size_t i = 0; i < raw.size(); ++i) {
        auto c = (unsigned char)raw[i];
        if (c == '\n') {
            out.emplace_back();
        } else if (c == '\t') {
            out.back() += "    ";
        } else if (c == 0x1b && i + 1 < raw.size()) {
            char kind = raw[++i];
            if (kind == '[') {  // CSI: hasta un byte entre @ y ~
                while (i + 1 < raw.size() && raw[i + 1] != '\n' && !(raw[i + 1] >= '@' && raw[i + 1] <= '~')) ++i;
                if (i + 1 < raw.size() && raw[i + 1] != '\n') ++i;
            } else if (kind == ']') {  // OSC: hasta BEL o ESC barra invertida
                while (i + 1 < raw.size() && raw[i + 1] != '\n' && raw[i + 1] != '\a' && raw[i + 1] != 0x1b) ++i;
                if (i + 1 < raw.size() && raw[i + 1] == 0x1b) ++i;
                if (i + 1 < raw.size() && raw[i + 1] != '\n') ++i;
            }
        } else if (c >= 32 && c != 127) {
            out.back() += (char)c;
        }
    }
    if (out.back().empty()) out.pop_back();
    if (out.size() > kLogLines) out.erase(out.begin(), out.end() - (long)kLogLines);
    return out;
}

std::string now() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char b[16];
    std::strftime(b, sizeof b, "%H:%M:%S", &tm);
    return b;
}

class Ui {
public:
    explicit Ui(UiContext ctx) : ctx_(std::move(ctx)) {}
    void run();

private:
    enum class Dialog { None, Pair, Confirm };
    enum Tab { kApps, kPeers, kActivity };

    void work();
    void refresh();
    void post(std::function<void()> job);
    void pull();

    void open_pairing();
    void close_dialog();
    void ask(std::string question, std::string action, std::function<void()> yes);
    void stop_selected();
    void delete_selected();
    void quit();
    bool on_event(const ui::Event& e);

    const AppRow* app() const { return in(view_.apps, app_i_); }
    const Peer* peer() const { return in(view_.peers, peer_i_); }
    template <class T>
    static const T* in(const std::vector<T>& v, int i) { return i >= 0 && (size_t)i < v.size() ? &v[(size_t)i] : nullptr; }

    Element header() const;
    Element apps_tab(Element menu) const;
    Element peers_tab(Element menu) const;
    Element activity_tab() const;
    Element pair_dialog() const;

    UiContext ctx_;
    ui::App screen_ = ui::App::Fullscreen();

    // Compartido con el hilo de trabajo.
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> jobs_;
    std::string wanted_log_;
    Snapshot shared_;
    std::deque<std::string> activity_;
    bool changed_ = true, wake_ = false, quit_ = false;
    fs::file_time_type peers_time_ = fs::file_time_type::min();  // solo lo usa ese hilo
    std::vector<Peer> peers_cache_;

    // Solo del hilo de la interfaz.
    Snapshot view_;
    std::vector<std::string> activity_view_, app_names_, peer_names_;
    const std::vector<std::string> tabs_{" Apps ", " Computadoras ", " Actividad "};
    int tab_ = 0, app_i_ = 0, peer_i_ = 0;
    Dialog dialog_ = Dialog::None;
    bool show_pair_ = false, show_confirm_ = false;
    std::shared_ptr<Pairing> pairing_;
    std::string question_, action_;
    std::function<void()> yes_;
    int confirm_i_ = 0;
};

// ---------- hilo de trabajo ----------

void Ui::post(std::function<void()> job) {
    std::lock_guard<std::mutex> l(m_);
    jobs_.push_back(std::move(job));
    cv_.notify_one();
}

void Ui::work() {
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> l(m_);
            cv_.wait_for(l, std::chrono::milliseconds(400), [&] { return quit_ || wake_ || !jobs_.empty(); });
            if (quit_) return;
            wake_ = false;
            if (!jobs_.empty()) {
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
        }
        if (ctx_.stop) {
            screen_.Exit();
            return;
        }
        try {
            if (job) job();
            refresh();
        } catch (const std::exception& e) {
            report(std::string("error: ") + e.what());
        }
        screen_.PostEvent(ui::Event::Custom);
    }
}

void Ui::refresh() {
    Snapshot s;
    for (auto& a : ctx_.apps.installed()) s.apps.push_back({a->id, a->status(), a->running()});
    if (auto t = ctx_.peers.changed(); t != peers_time_) {
        peers_time_ = t;
        peers_cache_ = ctx_.peers.all();
    }
    s.peers = peers_cache_;
    {
        std::lock_guard<std::mutex> l(m_);
        s.log_app = wanted_log_;
    }
    for (auto& a : s.apps)
        if (a.id == s.log_app) s.log = clean_lines(ctx_.apps.get(a.id, false)->log_tail(kLogBytes));
    std::lock_guard<std::mutex> l(m_);
    shared_ = std::move(s);
    changed_ = true;
}

// ---------- hilo de la interfaz ----------

// Trae lo ultimo del hilo de trabajo, sin perder que estaba elegido.
void Ui::pull() {
    std::string app_id = app() ? app()->id : "", peer_id = peer() ? peer()->fingerprint : "";
    std::lock_guard<std::mutex> l(m_);
    if (changed_) {
        changed_ = false;
        view_ = shared_;
        activity_view_.assign(activity_.begin(), activity_.end());
        app_names_.clear();
        peer_names_.clear();
        for (size_t i = 0; i < view_.apps.size(); ++i) {
            app_names_.push_back((view_.apps[i].running ? "● " : "○ ") + view_.apps[i].id);
            if (view_.apps[i].id == app_id) app_i_ = (int)i;
        }
        for (size_t i = 0; i < view_.peers.size(); ++i) {
            peer_names_.push_back(view_.peers[i].name + "  " + view_.peers[i].fingerprint.substr(0, 16));
            if (view_.peers[i].fingerprint == peer_id) peer_i_ = (int)i;
        }
        app_i_ = std::clamp(app_i_, 0, std::max(0, (int)view_.apps.size() - 1));
        peer_i_ = std::clamp(peer_i_, 0, std::max(0, (int)view_.peers.size() - 1));
    }
    std::string wanted = app() ? app()->id : "";
    if (wanted != wanted_log_) {
        wanted_log_ = wanted;
        wake_ = true;
        cv_.notify_one();
    }
}

void Ui::open_pairing() {
    pairing_ = std::make_shared<Pairing>();
    dialog_ = Dialog::Pair;
    std::thread([p = pairing_, opt = ctx_.pair, &peers = ctx_.peers] {
        std::string error = "El codigo vencio o se agotaron los intentos.";
        std::optional<Peer> peer;
        try {
            peer = pair_once(opt, peers, p->cancel,
                [&](const PairOffer& o) { std::lock_guard<std::mutex> l(p->m); p->offer = o; },
                [&](const std::string& ip, int fails) {
                    { std::lock_guard<std::mutex> l(p->m); p->fails = fails; }
                    report("emparejamiento: intento fallido desde " + ip);
                });
        } catch (const std::exception& e) {
            error = e.what();
        }
        if (peer) report("emparejado con " + peer->name + " (" + peer->host + ")");
        std::lock_guard<std::mutex> l(p->m);
        p->done = true;
        if (peer) p->result = peer->name.empty() ? "la otra computadora" : peer->name;
        else p->error = error;
    }).detach();
}

void Ui::close_dialog() {
    if (pairing_) pairing_->cancel = true;
    pairing_.reset();
    yes_ = nullptr;
    dialog_ = Dialog::None;
}

void Ui::ask(std::string question, std::string action, std::function<void()> yes) {
    question_ = std::move(question);
    action_ = " " + action + " ";
    yes_ = std::move(yes);
    confirm_i_ = 0;  // arranca en Cancelar
    dialog_ = Dialog::Confirm;
}

void Ui::stop_selected() {
    if (tab_ != kApps || !app() || !app()->running) return;
    post([this, id = app()->id] {
        if (ctx_.apps.get(id, true)->stop()) report(id + ": detenida desde este equipo");
    });
}

void Ui::delete_selected() {
    if (tab_ == kApps && app()) {
        std::string id = app()->id;
        ask("¿Desinstalar " + id + "? Se borra su carpeta, con lo que haya guardado ahi.", "Desinstalar", [this, id] {
            post([this, id] {
                ctx_.apps.get(id, true)->uninstall();
                report(id + ": desinstalada desde este equipo");
            });
        });
    } else if (tab_ == kPeers && peer()) {
        Peer p = *peer();
        ask("¿Quitarle el acceso a " + p.name + "? Para volver a usarla hay que emparejarla de nuevo.", "Quitar acceso", [this, p] {
            post([this, p] {
                if (ctx_.peers.remove(p.fingerprint)) report("acceso quitado a " + p.name);
            });
        });
    }
}

void Ui::quit() {
    auto running = std::count_if(view_.apps.begin(), view_.apps.end(), [](const AppRow& a) { return a.running; });
    if (!running) return screen_.Exit();
    ask("Hay " + std::to_string(running) + (running == 1 ? " app corriendo" : " apps corriendo") + ". Al salir se cierran.", "Salir",
        [this] { screen_.Exit(); });
}

bool Ui::on_event(const ui::Event& e) {
    if (e == ui::Event::Custom) {
        pull();
        return true;
    }
    if (e == ui::Event::CtrlC) return false;  // la maneja FTXUI: sale siempre, sin preguntar
    if (dialog_ != Dialog::None) {
        bool finished = false;
        if (pairing_) {
            std::lock_guard<std::mutex> l(pairing_->m);
            finished = pairing_->done;
        }
        if (e == ui::Event::Escape || (finished && e == ui::Event::Return)) {
            close_dialog();
            return true;
        }
        return false;
    }
    if (e == ui::Event::Tab || e == ui::Event::ArrowRight) tab_ = (tab_ + 1) % 3;
    else if (e == ui::Event::TabReverse || e == ui::Event::ArrowLeft) tab_ = (tab_ + 2) % 3;
    else if (e == ui::Event::Character('1')) tab_ = kApps;
    else if (e == ui::Event::Character('2')) tab_ = kPeers;
    else if (e == ui::Event::Character('3')) tab_ = kActivity;
    else if (e == ui::Event::Character('p')) open_pairing();
    else if (e == ui::Event::Character('d')) stop_selected();
    else if (e == ui::Event::Character('x') || e == ui::Event::Delete) delete_selected();
    else if (e == ui::Event::Character('q')) quit();
    else return false;
    return true;
}

// ---------- dibujo ----------

Element Ui::header() const {
    return ui::hbox({text(" ddbd ") | ui::bold | ui::inverted, text("  " + host_name() + " (" + os_name() + "-" + arch_name() + ")"),
                     ui::filler(), text("● ") | ui::color(ui::Color::Green), text("puerto " + std::to_string(ctx_.pair.agent_port) + " ")});
}

// Con un margen vacio alrededor: si no, sus bordes se fusionan con los de lo que tapa.
static Element popup(const std::string& title, Element content) {
    auto box = ui::window(text(" " + title + " "), std::move(content)) | ui::size(ui::WIDTH, ui::EQUAL, 50);
    return ui::vbox({text(""), ui::hbox({text(" "), std::move(box), text(" ")}), text("")}) | ui::clear_under;
}

static Element hint(const std::string& title, const std::string& detail) {
    return ui::vbox({ui::filler(), text(title) | ui::bold | ui::center, ui::paragraphAlignCenter(detail) | ui::dim, ui::filler()}) | ui::flex;
}

Element Ui::apps_tab(Element menu) const {
    if (view_.apps.empty())
        return view_.peers.empty() ? hint("Todavia no hay computadoras autorizadas", "Apreta p para emparejar la primera")
                                   : hint("Todavia no hay apps", "Ejecuta \"ddb-dev debug\" en la otra computadora");
    Elements log;
    if (app() && view_.log_app == app()->id)
        for (auto& l : view_.log) log.push_back(text(l));
    if (log.empty()) log.push_back(text("sin salida todavia") | ui::dim);
    auto status = text(app() ? " " + app()->status + " " : "");
    return ui::hbox({ui::window(text(" Apps "), std::move(menu) | ui::yframe) | ui::size(ui::WIDTH, ui::EQUAL, 28),
                     ui::window(app() && app()->running ? status | ui::color(ui::Color::Green) : status,
                                ui::vbox(std::move(log)) | ui::focusPositionRelative(0, 1) | ui::yframe | ui::flex) | ui::flex});
}

Element Ui::peers_tab(Element menu) const {
    if (view_.peers.empty()) return hint("Ninguna computadora autorizada", "Apreta p para emparejar la primera");
    return ui::window(text(" Pueden ejecutar apps en este equipo "), std::move(menu) | ui::yframe | ui::flex) | ui::flex;
}

Element Ui::activity_tab() const {
    Elements lines;
    for (auto& l : activity_view_) lines.push_back(ui::paragraph(l));
    return ui::window(text(" Actividad "), ui::vbox(std::move(lines)) | ui::focusPositionRelative(0, 1) | ui::yframe | ui::flex) | ui::flex;
}

Element Ui::pair_dialog() const {
    Elements body;
    if (pairing_) {
        std::lock_guard<std::mutex> l(pairing_->m);
        auto left = std::chrono::duration_cast<std::chrono::seconds>(pairing_->end - Clock::now()).count();
        if (!pairing_->result.empty()) {
            body = {text("Emparejado con " + pairing_->result) | ui::bold | ui::color(ui::Color::Green) | ui::center};
        } else if (pairing_->done) {
            body = {ui::paragraph(pairing_->error) | ui::color(ui::Color::Red)};
        } else if (pairing_->offer.code.empty()) {
            body = {text("Preparando el codigo...")};
        } else {
            std::string code;
            for (char c : pairing_->offer.code) code += std::string(code.empty() ? "" : " ") + c;
            body = {text("En la otra computadora ejecuta:"), text("")};
            for (auto& a : pairing_->offer.addresses) body.push_back(text("  ddb pair " + a) | ui::bold);
            if (pairing_->offer.addresses.size() > 1) body.push_back(text("  (la direccion que este en su misma red)") | ui::dim);
            body.push_back(text(""));
            body.push_back(text("e ingresa este codigo:"));
            body.push_back(text("   " + code + "   ") | ui::bold | ui::border | ui::center);
            body.push_back(text("Vence en " + std::to_string(std::max<long long>(0, left)) + " s") | ui::dim | ui::center);
            if (pairing_->fails)
                body.push_back(text("Intentos fallidos: " + std::to_string(pairing_->fails) + " de " + std::to_string(kPairAttempts)) |
                               ui::color(ui::Color::Yellow) | ui::center);
        }
    }
    body.push_back(ui::separatorEmpty());
    return ui::vbox(std::move(body));
}

void Ui::run() {
    report_to([this](const std::string& line) {
        std::lock_guard<std::mutex> l(m_);
        activity_.push_back(now() + "  " + line);
        if (activity_.size() > kActivityLines) activity_.pop_front();
        changed_ = true;
    });
    for (auto& n : ctx_.notices) report(n);

    auto app_menu = ui::Menu(&app_names_, &app_i_), peer_menu = ui::Menu(&peer_names_, &peer_i_);
    auto nothing = ui::Renderer([] { return text(""); });
    auto body = ui::Container::Tab({app_menu, peer_menu, nothing}, &tab_);

    // Los botones son para el mouse: con el teclado alcanza la letra que muestran.
    auto button = [](const std::string& label, std::function<void()> f) { return ui::Button(label, std::move(f), ui::ButtonOption::Ascii()); };
    auto b_pair = button("p Emparejar", [this] { open_pairing(); });
    auto b_stop = button("d Detener", [this] { stop_selected(); });
    auto b_del = button("x Desinstalar", [this] { delete_selected(); });
    auto b_revoke = button("x Quitar acceso", [this] { delete_selected(); });
    auto b_quit = button("q Salir", [this] { quit(); });
    auto tabs_look = ui::MenuOption::Toggle();
    tabs_look.elements_infix = [] { return text(" "); };
    auto tabs = ui::Menu(&tabs_, &tab_, tabs_look);
    auto mouse = ui::Container::Horizontal({tabs, b_pair, b_stop | ui::Maybe([this] { return tab_ == kApps && app() && app()->running; }),
                                            b_del | ui::Maybe([this] { return tab_ == kApps && app(); }),
                                            b_revoke | ui::Maybe([this] { return tab_ == kPeers && peer(); }), b_quit});
    auto main = ui::Renderer(ui::Container::Vertical({body, mouse}), [=] {
        Element content = tab_ == kApps ? apps_tab(app_menu->Render()) : tab_ == kPeers ? peers_tab(peer_menu->Render()) : activity_tab();
        Elements bar{b_pair->Render()};
        if (tab_ == kApps && app() && app()->running) bar.push_back(b_stop->Render());
        if (tab_ == kApps && app()) bar.push_back(b_del->Render());
        if (tab_ == kPeers && peer()) bar.push_back(b_revoke->Render());
        bar.push_back(b_quit->Render());
        bar.push_back(ui::filler());
        bar.push_back(text("Tab: cambiar de pestaña ") | ui::dim);
        return ui::vbox({header(), tabs->Render(), std::move(content) | ui::flex, ui::hbox(std::move(bar))});
    });

    auto b_close = button("Esc Cerrar", [this] { close_dialog(); });
    auto pair = ui::Renderer(b_close, [=] {
        return popup("Emparejar", ui::vbox({pair_dialog(), b_close->Render() | ui::center}));
    });
    auto b_no = button("Cancelar", [this] { close_dialog(); });
    auto b_yes = ui::Button(&action_, [this] {
        auto yes = std::move(yes_);
        close_dialog();
        if (yes) yes();
    }, ui::ButtonOption::Ascii());
    auto choice = ui::Container::Horizontal({b_no, b_yes}, &confirm_i_);
    auto confirm = ui::Renderer(choice, [=] {
        return popup("Confirmar", ui::vbox({ui::paragraph(question_), ui::separatorEmpty(),
                          ui::hbox({b_no->Render(), text("  "), b_yes->Render()}) | ui::center}));
    });

    auto root = ui::CatchEvent(main | ui::Modal(pair, &show_pair_) | ui::Modal(confirm, &show_confirm_), [&](const ui::Event& e) {
        bool handled = on_event(e);
        // Con el mouse se puede dejar el foco en un boton: las flechas siempre mueven la lista.
        if (!handled && dialog_ == Dialog::None && (e == ui::Event::ArrowUp || e == ui::Event::ArrowDown)) {
            body->TakeFocus();
            body->OnEvent(e);
            handled = true;
        }
        return handled;
    });
    // Las ventanas siguen a dialog_, que tambien cambian los botones.
    auto top = ui::Renderer(root, [&] {
        show_pair_ = dialog_ == Dialog::Pair;
        show_confirm_ = dialog_ == Dialog::Confirm;
        pull();
        return root->Render();
    });

    std::thread worker([this] { work(); });
    screen_.Loop(top);
    if (pairing_) pairing_->cancel = true;
    {
        std::lock_guard<std::mutex> l(m_);
        quit_ = true;
        cv_.notify_one();
    }
    worker.join();
    report_to(nullptr);
}

}  // namespace

void run_ui(UiContext ctx) { Ui(std::move(ctx)).run(); }
