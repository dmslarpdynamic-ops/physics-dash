#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <unordered_map>
#include <vector>
#include <cmath>
#include <algorithm>
#include <cstdint>
using namespace geode::prelude;

struct Body {
    GameObject* obj = nullptr;
    CCPoint start, pos, vel{0, 0};
    CCSize half;
    bool asleep = false, grounded = false;
    int calm = 0;
};

static bool inGroup(GameObject* o, int g) {
    if (!o || !o->m_groups) return false;
    for (auto v : *o->m_groups) if (v == g) return true;
    return false;
}

static float rMinX(const CCRect& r) { return r.origin.x; }
static float rMaxX(const CCRect& r) { return r.origin.x + r.size.width; }
static float rMinY(const CCRect& r) { return r.origin.y; }
static float rMaxY(const CCRect& r) { return r.origin.y + r.size.height; }
static bool overlap(const CCRect& a, const CCRect& b) {
    return rMinX(a) < rMaxX(b) && rMaxX(a) > rMinX(b) && rMinY(a) < rMaxY(b) && rMaxY(a) > rMinY(b);
}

static CCRect rectAt(CCPoint p, CCSize h) {
    return CCRect(p.x - h.width, p.y - h.height, h.width * 2, h.height * 2);
}

struct Grid {
    static constexpr float C = 60.f;
    std::unordered_map<int64_t, std::vector<CCRect>> cells;
    static int64_t key(int x, int y) { return (int64_t(x) << 32) ^ uint32_t(y); }
    void add(CCRect r) {
        for (int x = (int)floorf(rMinX(r) / C); x <= (int)floorf(rMaxX(r) / C); x++)
            for (int y = (int)floorf(rMinY(r) / C); y <= (int)floorf(rMaxY(r) / C); y++)
                cells[key(x, y)].push_back(r);
    }
    template <class F> void query(CCRect r, F&& f) {
        for (int x = (int)floorf(rMinX(r) / C); x <= (int)floorf(rMaxX(r) / C); x++)
            for (int y = (int)floorf(rMinY(r) / C); y <= (int)floorf(rMaxY(r) / C); y++) {
                auto it = cells.find(key(x, y));
                if (it != cells.end()) for (auto& s : it->second) f(s);
            }
    }
};

class $modify(PhysPlayLayer, PlayLayer) {
    struct Fields {
        std::vector<Body> bodies;
        std::vector<CCRect> lifts;
        Grid grid;
        float accum = 0.f, prevPX = 0.f;
        bool ready = false;
    };

    void setupHasCompleted() {
        PlayLayer::setupHasCompleted();
        auto f = m_fields.self();
        int bg = Mod::get()->getSettingValue<int64_t>("block-group");
        int lg = Mod::get()->getSettingValue<int64_t>("lift-group");
        for (auto obj : CCArrayExt<GameObject*>(m_objects)) {
            if (inGroup(obj, bg)) {
                Body b;
                b.obj = obj; b.pos = b.start = obj->getPosition();
                auto r = obj->getObjectRect();
                b.half = CCSize(r.size.width / 2, r.size.height / 2);
                f->bodies.push_back(b);
            } else if (inGroup(obj, lg)) {
                f->lifts.push_back(obj->getObjectRect());
            } else if (obj->m_objectType == GameObjectType::Solid) {
                f->grid.add(obj->getObjectRect());
            }
        }
        f->prevPX = m_player1->getPositionX();
        f->ready = true;
    }

    void resetLevel() {
        PlayLayer::resetLevel();
        auto f = m_fields.self();
        for (auto& b : f->bodies) {
            b.pos = b.start; b.vel = {0, 0}; b.asleep = false; b.calm = 0;
            b.obj->setPosition(b.pos);
        }
    }

    void postUpdate(float dt) {
        PlayLayer::postUpdate(dt);
        auto f = m_fields.self();
        if (!f->ready || f->bodies.empty()) return;

        float px = m_player1->getPositionX();
        float pvx = dt > 0 ? (px - f->prevPX) / dt : 0.f;
        f->prevPX = px;

        f->accum += std::min(dt, 0.05f);
        constexpr float H = 1.f / 120.f;
        while (f->accum >= H) { f->accum -= H; step(H, pvx); }
    }

    void step(float h, float pvx) {
        auto f = m_fields.self();
        auto mod = Mod::get();
        float g = mod->getSettingValue<double>("gravity");
        float mu = mod->getSettingValue<double>("friction");
        float bounce = mod->getSettingValue<double>("bounce");
        float mass = mod->getSettingValue<double>("mass");
        float lift = mod->getSettingValue<double>("lift");
        float wake = mod->getSettingValue<double>("wake-distance");

        CCRect pr = m_player1->getObjectRect();
        CCRect pushBox(pr.origin.x - 3.f, pr.origin.y + 4.f, pr.size.width + 6.f, pr.size.height - 4.f);
        float playerX = m_player1->getPositionX();

        for (auto& b : f->bodies) {
            if (std::fabs(b.pos.x - playerX) > wake) continue;

            CCRect br = rectAt(b.pos, b.half);
            if (overlap(pushBox, br) && std::fabs(pvx) > 1.f) {
                float want = pvx * 0.9f / mass;
                if ((want > 0 && b.vel.x < want) || (want < 0 && b.vel.x > want)) b.vel.x = want;
                b.asleep = false; b.calm = 0;
            }
            if (b.asleep) continue;

            for (auto& z : f->lifts) if (overlap(z, br)) b.vel.y += lift * h;

            b.vel.y -= g * h;
            b.vel.y = std::max(b.vel.y, -2500.f);

            if (b.grounded) {
                float fr = mu * g * h;
                b.vel.x = std::fabs(b.vel.x) <= fr ? 0.f : b.vel.x - std::copysign(fr, b.vel.x);
            }

            b.pos.x += b.vel.x * h;
            collide(b, true, bounce);
            b.grounded = false;
            b.pos.y += b.vel.y * h;
            collide(b, false, bounce);

            if (std::fabs(b.vel.x) < 2.f && std::fabs(b.vel.y) < 2.f && b.grounded) {
                if (++b.calm > 60) { b.asleep = true; b.vel = {0, 0}; }
            } else b.calm = 0;

            b.obj->setPosition(b.pos);
        }
    }

    void collide(Body& b, bool xAxis, float bounce) {
        auto f = m_fields.self();
        CCRect br = rectAt(b.pos, b.half);
        auto resolve = [&](const CCRect& s) {
            if (!overlap(br, s)) return;
            if (xAxis) {
                b.pos.x = b.vel.x > 0 ? rMinX(s) - b.half.width : rMaxX(s) + b.half.width;
                b.vel.x = -b.vel.x * bounce;
            } else {
                if (b.vel.y <= 0) { b.pos.y = rMaxY(s) + b.half.height; b.grounded = true; }
                else b.pos.y = rMinY(s) - b.half.height;
                b.vel.y = std::fabs(b.vel.y) > 120.f ? -b.vel.y * bounce : 0.f;
            }
            br = rectAt(b.pos, b.half);
        };
        f->grid.query(br, resolve);
        for (auto& o : f->bodies) {
            if (&o == &b) continue;
            if (std::fabs(o.pos.x - b.pos.x) > 80.f) continue;
            resolve(rectAt(o.pos, o.half));
        }
    }
};
