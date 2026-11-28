#include <Geode/Geode.hpp>
#include <Geode/ui/Notification.hpp>
#include <Geode/modify/EditorPauseLayer.hpp>
#include <atomic>
#include <thread>
#include <random>
#include <fstream>
#include <sstream>
#include <memory>
#include "convert.hpp"

using namespace geode::prelude;

static std::atomic<bool> g_running{false};
static std::atomic<bool> g_cancel{false};
static std::atomic<int>  g_progress{0};

static void note(std::string const& s, NotificationIcon icon = NotificationIcon::Info) {
    Notification::create(s, icon)->show();
}

// ---------- картинка -> уменьшенный буфер ----------
static i2g::Image toTarget(CCImage* im, int maxW) {
    int w = im->getWidth(), h = im->getHeight();
    auto d = im->getData();
    int bpp = im->hasAlpha() ? 4 : 3;
    int W = std::min(maxW, w);
    int H = std::max(1, (int)std::round(h * (float)W / w));
    i2g::Image out; out.w = W; out.h = H; out.rgb.resize((size_t)W * H * 3);
    for (int y = 0; y < H; ++y) {
        int sy0 = (int)((long long)y * h / H), sy1 = std::max(sy0 + 1, (int)((long long)(y + 1) * h / H));
        for (int x = 0; x < W; ++x) {
            int sx0 = (int)((long long)x * w / W), sx1 = std::max(sx0 + 1, (int)((long long)(x + 1) * w / W));
            float acc[3] = {0, 0, 0}; int n = 0;
            for (int sy = sy0; sy < sy1 && sy < h; ++sy)
                for (int sx = sx0; sx < sx1 && sx < w; ++sx) {
                    auto p = d + ((size_t)sy * w + sx) * bpp;
                    float a = bpp == 4 ? p[3] / 255.f : 1.f;
                    for (int k = 0; k < 3; ++k) acc[k] += (p[k] / 255.f) * a + (1 - a);
                    ++n;
                }
            for (int k = 0; k < 3; ++k) out.rgb[((size_t)y * W + x) * 3 + k] = n ? acc[k] / n : 1.f;
        }
    }
    return out;
}

// ---------- маски спрайтов (нужен GL-контекст, главный поток) ----------
static std::vector<i2g::Mask> buildMasks(int want, int maxId = 2200) {
    auto tb = ObjectToolbox::sharedState();
    auto cache = CCSpriteFrameCache::sharedSpriteFrameCache();
    std::vector<int> ids;

    // Свой список ID: config/ids.txt (по одному числу через пробел/перенос)
    auto idsFile = Mod::get()->getConfigDir() / "ids.txt";
    if (std::filesystem::exists(idsFile)) {
        std::ifstream f(idsFile);
        int v;
        while (f >> v) ids.push_back(v);
    }
    if (ids.empty()) {
        // Автоподбор: все объекты типа Decoration
        for (int id = 1; id <= maxId; ++id) {
            const char* fn = tb->intKeyToFrame(id);
            if (!fn || !*fn) continue;
            if (!cache->spriteFrameByName(fn)) continue;
            auto o = GameObject::createWithKey(id);
            if (o && o->m_objectType == GameObjectType::Decoration) ids.push_back(id);
        }
    }
    std::mt19937 rng(777);
    std::shuffle(ids.begin(), ids.end(), rng);

    std::vector<i2g::Mask> masks;
    for (int id : ids) {
        if ((int)masks.size() >= want) break;
        const char* fn = tb->intKeyToFrame(id);
        if (!fn || !*fn || !cache->spriteFrameByName(fn)) continue;
        auto spr = CCSprite::createWithSpriteFrameName(fn);
        if (!spr) continue;
        auto cs = spr->getContentSize();
        if (cs.width < 2 || cs.height < 2) continue;
        float sc = 32.f / std::max(cs.width, cs.height);
        spr->setScale(sc);
        int rw = std::max(1, (int)std::ceil(cs.width * sc));
        int rh = std::max(1, (int)std::ceil(cs.height * sc));
        auto rt = CCRenderTexture::create(rw, rh);
        if (!rt) continue;
        rt->beginWithClear(0, 0, 0, 0);
        spr->setPosition({rw / 2.f, rh / 2.f});
        spr->visit();
        rt->end();
        auto im = rt->newCCImage(true);
        if (!im) continue;
        i2g::Mask m;
        m.id = id; m.w = im->getWidth(); m.h = im->getHeight();
        m.uw = cs.width; m.uh = cs.height;
        m.a.resize((size_t)m.w * m.h);
        auto d = im->getData();
        double cov = 0;
        for (size_t i = 0; i < m.a.size(); ++i) { m.a[i] = d[i * 4 + 3] / 255.f; cov += m.a[i]; }
        im->release();
        if (cov / m.a.size() < 0.04) continue;
        masks.push_back(std::move(m));
    }
    return masks;
}

// ---------- создание объектов в редакторе пачками ----------
static void createBatch(LevelEditorLayer* lel, std::shared_ptr<std::vector<std::string>> lines, size_t idx) {
    if (!lel->getParent()) { lel->release(); g_running = false; return; }
    std::string s;
    for (int n = 0; n < 300 && idx < lines->size(); ++n) s += (*lines)[idx++];
    lel->createObjectsFromString(s, true, true);
    if (idx < lines->size()) {
        Loader::get()->queueInMainThread([lel, lines, idx] { createBatch(lel, lines, idx); });
    } else {
        lel->release();
        g_running = false;
        note("Готово: " + std::to_string(lines->size()) + " объектов", NotificationIcon::Success);
    }
}

static void startConversion(LevelEditorLayer* lel) {
    if (g_running) { g_cancel = true; note("Останавливаю..."); return; }

    auto dir = Mod::get()->getConfigDir();
    std::filesystem::path img;
    for (auto n : {"input.png", "input.jpg", "input.jpeg"})
        if (std::filesystem::exists(dir / n)) { img = dir / n; break; }
    if (img.empty()) {
        note("Положи input.png в: " + dir.string(), NotificationIcon::Error);
        return;
    }
    auto bytes = utils::file::readBinary(img);
    if (bytes.isErr()) { note("Не удалось прочитать файл", NotificationIcon::Error); return; }
    auto data = bytes.unwrap();
    auto ci = new CCImage();
    if (!ci->initWithImageData(data.data(), (int)data.size())) {
        ci->release(); note("Не удалось декодировать картинку", NotificationIcon::Error); return;
    }

    auto m = Mod::get();
    int objects  = (int)m->getSettingValue<int64_t>("objects");
    int tries    = (int)m->getSettingValue<int64_t>("tries");
    int sprites  = (int)m->getSettingValue<int64_t>("sprites");
    int colors   = (int)m->getSettingValue<int64_t>("colors");
    int startCh  = (int)m->getSettingValue<int64_t>("start_channel");
    int res      = (int)m->getSettingValue<int64_t>("resolution");
    int blocks   = (int)m->getSettingValue<int64_t>("width_blocks");
    float minPx  = (float)m->getSettingValue<double>("min_px");
    float maxFr  = (float)m->getSettingValue<double>("max_frac");
    int rotStep  = (int)m->getSettingValue<int64_t>("rot_step");
    int sx       = (int)m->getSettingValue<int64_t>("start_x");
    int sy       = (int)m->getSettingValue<int64_t>("start_y");
    int zl       = (int)m->getSettingValue<int64_t>("z_layer");

    note("Подготовка спрайтов...", NotificationIcon::Loading);
    auto target = std::make_shared<i2g::Image>(toTarget(ci, res));
    ci->release();
    auto masks = std::make_shared<std::vector<i2g::Mask>>(buildMasks(sprites));
    if (masks->empty()) { note("Не нашёл подходящих спрайтов", NotificationIcon::Error); return; }

    i2g::Params p;
    p.objects = objects; p.tries = tries; p.colors = colors;
    p.minPx = minPx; p.maxFrac = maxFr; p.rotStep = (float)rotStep;
    float upp = blocks * 30.f / target->w;

    g_running = true; g_cancel = false; g_progress = 0;
    lel->retain();
    note("Считаю (" + std::to_string(masks->size()) + " спрайтов). Нажми кнопку ещё раз, чтобы остановить.",
         NotificationIcon::Loading);

    std::thread([=] {
        auto out = std::make_shared<i2g::Output>(i2g::run(*target, *masks, p, upp, g_cancel, g_progress));
        Loader::get()->queueInMainThread([=] {
            if (out->objs.empty()) { lel->release(); g_running = false; note("Ничего не получилось", NotificationIcon::Error); return; }
            auto lines = std::make_shared<std::vector<std::string>>();
            char buf[256];
            // Триггеры цвета для использованных каналов
            std::vector<int> used(out->palette.size(), 0);
            for (auto& o : out->objs) used[o.col] = 1;
            int row = 0;
            for (size_t k = 0; k < used.size(); ++k) {
                if (!used[k]) continue;
                auto& c = out->palette[k];
                snprintf(buf, sizeof buf, "1,899,2,%d,3,%d,7,%d,8,%d,9,%d,10,0,23,%d,35,1;",
                         sx - 60, sy + row * 30, (int)(c[0] * 255), (int)(c[1] * 255), (int)(c[2] * 255), startCh + (int)k);
                lines->push_back(buf);
                ++row;
            }
            int z = 0;
            for (auto& o : out->objs) {
                snprintf(buf, sizeof buf, "1,%d,2,%.2f,3,%.2f,6,%.1f,32,%.3f,21,%d,24,%d,25,%d;",
                         o.id, sx + o.x * upp, sy + (target->h - o.y) * upp, o.rot, o.scale,
                         startCh + o.col, zl, z++);
                lines->push_back(buf);
            }
            createBatch(lel, lines, 0);
        });
    }).detach();
}

// ---------- кнопка в меню паузы редактора ----------
#include <Geode/modify/EditorPauseLayer.hpp>
class $modify(I2GPause, EditorPauseLayer) {
    bool init(LevelEditorLayer* lel) {
        if (!EditorPauseLayer::init(lel)) return false;
        auto menu = CCMenu::create();
        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Img>Obj"), this, menu_selector(I2GPause::onI2G));
        menu->addChild(btn);
        menu->setPosition({70.f, 30.f});
        this->addChild(menu);
        return true;
    }
    void onI2G(CCObject*) { startConversion(m_editorLayer); }
};
