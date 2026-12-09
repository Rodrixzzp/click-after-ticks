// Click After Ticks
//  1) Modos con salto (cubo, bola, robot, arana): un clic temprano se retiene unos ticks y se
//     ejecuta cuando el jugador puede actuar (suelo u orbe). Fuerza ajustable por modo.
//  2) Spam recto (wave, opcionalmente nave/UFO): alinea tus clics a un ritmo fijo (por defecto
//     16 clics/s) para que el spam salga perfectamente parejo.
#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <cmath>
#include <deque>

using namespace geode::prelude;

// Modos donde un clic solo vale si estas en el suelo o tocando un orbe.
static bool needsContact(PlayerObject* p) {
    return p && !p->m_isShip && !p->m_isBird && !p->m_isDart && !p->m_isSwing;
}

// Fuerza (en ticks) segun el modo actual. 0 = no corregir en ese modo.
static int ticksFor(PlayerObject* p) {
    if (!p) return 0;
    auto mod = Mod::get();
    if (p->m_isRobot) return static_cast<int>(mod->getSettingValue<int64_t>("ticks-robot"));
    if (p->m_isSpider) return static_cast<int>(mod->getSettingValue<int64_t>("ticks-spider"));
    if (p->m_isBall) return static_cast<int>(mod->getSettingValue<int64_t>("ticks-ball"));
    return static_cast<int>(mod->getSettingValue<int64_t>("ticks-cube"));
}

static bool canAct(PlayerObject* p) {
    if (!p) return true;
    if (p->m_isOnGround) return true;
    auto rings = p->m_touchingRings;
    return rings && rings->count() > 0;
}

// Modos donde se aplica el spam recto.
static bool spamApplies(PlayerObject* p) {
    if (!p) return false;
    auto mod = Mod::get();
    if (!mod->getSettingValue<bool>("spam-snap")) return false;
    if (p->m_isDart) return true;
    if (p->m_isShip || p->m_isBird) return mod->getSettingValue<bool>("spam-ship-ufo");
    return false;
}

static bool assistActive() {
    auto mod = Mod::get();
    if (!mod->getSettingValue<bool>("enabled")) return false;
    if (mod->getSettingValue<bool>("practice-only")) {
        auto pl = PlayLayer::get();
        return pl && pl->m_isPracticeMode;
    }
    return true;
}

class $modify(AssistLayer, GJBaseGameLayer) {
    struct SnapEvent {
        bool down;
        int button;
        bool isPlayer1;
        double due;
    };

    struct Fields {
        // Clic retenido (modos con salto)
        bool pending = false;
        bool releaseQueued = false;
        bool isPlayer1 = true;
        int button = 1;
        float waited = 0.f;
        // Entrega interna (evita volver a procesar lo que el mod mismo envia)
        bool delivering = false;
        // Spam recto
        std::deque<SnapEvent> queue;
        double clock = 0.0;      // tiempo acumulado, en segundos
        double anchor = 0.0;     // inicio de la racha actual
        double lastInput = -1.0; // ultimo clic recibido
        double lastDue = -1.0;   // ultimo evento programado
    };

    PlayerObject* target() {
        return m_fields->isPlayer1 ? m_player1 : m_player2;
    }

    void clearPending() {
        m_fields->pending = false;
        m_fields->releaseQueued = false;
        m_fields->waited = 0.f;
    }

    void clearSnap() {
        m_fields->queue.clear();
        m_fields->lastInput = -1.0;
        m_fields->lastDue = -1.0;
    }

    void deliver(bool down, int button, bool isPlayer1) {
        m_fields->delivering = true;
        this->handleButton(down, button, isPlayer1);
        m_fields->delivering = false;
    }

    void handleButton(bool down, int button, bool isPlayer1) {
        auto f = m_fields.self();
        if (f->delivering || button != 1) {
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            return;
        }
        if (!assistActive()) {
            this->clearPending();
            this->clearSnap();
            GJBaseGameLayer::handleButton(down, button, isPlayer1);
            return;
        }

        auto p = isPlayer1 ? m_player1 : m_player2;

        // ---- Spam recto ----
        if (spamApplies(p)) {
            double cps = static_cast<double>(Mod::get()->getSettingValue<int64_t>("spam-cps"));
            double step = 1.0 / (2.0 * cps); // 1 clic = apretar + soltar
            double now = f->clock;

            bool newBurst = f->queue.empty() && (f->lastInput < 0.0 || now - f->lastInput > 3.0 * step);
            f->lastInput = now;

            if (newBurst) {
                // Primer evento de la racha: sale al instante y fija la cuadricula.
                f->anchor = now;
                f->lastDue = now;
                GJBaseGameLayer::handleButton(down, button, isPlayer1);
                return;
            }

            double k = std::ceil((now - f->anchor) / step - 1e-9);
            double due = f->anchor + k * step;
            if (due <= f->lastDue + 1e-9) due = f->lastDue + step; // mantiene el orden
            f->lastDue = due;
            f->queue.push_back({down, button, isPlayer1, due});
            return;
        }

        // ---- Clic temprano en modos con salto ----
        if (down) {
            if (!needsContact(p) || ticksFor(p) <= 0 || canAct(p)) {
                GJBaseGameLayer::handleButton(down, button, isPlayer1);
                return;
            }
            f->pending = true;
            f->releaseQueued = false;
            f->isPlayer1 = isPlayer1;
            f->button = button;
            f->waited = 0.f;
            return;
        }

        // Soltar mientras hay un clic retenido: se suelta justo despues de ejecutarlo.
        if (f->pending && f->isPlayer1 == isPlayer1) {
            f->releaseQueued = true;
            return;
        }
        GJBaseGameLayer::handleButton(down, button, isPlayer1);
    }

    void processCommands(float dt, bool isHalfTick, bool isLastTick) {
        auto f = m_fields.self();
        f->clock += dt;

        // Entrega los eventos del spam recto cuya hora ya llego.
        while (!f->queue.empty() && f->queue.front().due <= f->clock + 1e-9) {
            auto ev = f->queue.front();
            f->queue.pop_front();
            this->deliver(ev.down, ev.button, ev.isPlayer1);
        }

        // Clic retenido (modos con salto).
        if (f->pending) {
            f->waited += dt;
            auto p = this->target();
            // 1 tick = 1/240 de segundo.
            float maxWait = static_cast<float>(ticksFor(p)) / 240.f;
            if (!assistActive() || !needsContact(p) || canAct(p) || f->waited >= maxWait) {
                bool release = f->releaseQueued;
                bool p1 = f->isPlayer1;
                int btn = f->button;
                this->clearPending();
                this->deliver(true, btn, p1);
                if (release) this->deliver(false, btn, p1);
            }
        }
        GJBaseGameLayer::processCommands(dt, isHalfTick, isLastTick);
    }
};
