#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/utils/base64.hpp>
using namespace geode::prelude;

constexpr int W = 8, H = 6, D = 4;
constexpr float CELL = 30.f;
constexpr float APPROACH = 400.f;   // camera distance at which 3D starts
constexpr float CAM_OFFSET = 75.f;  // camera center minus player X
static std::vector<Ref<GameObject>> s_built;

constexpr float DEG = 0.01745329f;
struct V3 { float x, y, z; };
struct Face { int v[4]; int kind; float voxelDist, faceDist; };  // v = BL, BR, TL, TR
static char const* NAMES[9] = { "DOWN LEFT", "DOWN", "DOWN RIGHT", "LEFT", "CENTER",
                                "RIGHT", "UP LEFT", "UP", "UP RIGHT" };

static int vid(int i, int j, int k) { return i + (W + 1) * (j + (H + 1) * k); }
static int depthOf(int id) { return id / ((W + 1) * (H + 1)); }
static float persp(int k, int p) { return 1.f / (1.f + k * p * 0.05f); }
static V3 corner(int id) {
    int i = id % (W + 1), j = id / (W + 1) % (H + 1);
    return { (i - W / 2.f) * CELL, (j - H / 2.f) * CELL, (depthOf(id) - D / 2.f) * CELL };
}
// view 0..8: column = left/center/right, row = down/center/up
static V3 rot(V3 p, int view, int angle) {
    float a = -(view % 3 - 1) * angle * DEG, b = (view / 3 - 1) * angle * DEG;
    float x = p.x * std::cos(a) - p.z * std::sin(a), z = p.x * std::sin(a) + p.z * std::cos(a);
    return { x, p.y * std::cos(b) + z * std::sin(b), z * std::cos(b) - p.y * std::sin(b) };
}
static CCPoint project(int id, int view, int angle, int p, float ey) {
    V3 q = rot(corner(id), view, angle);
    float F = 600.f / p, s = F / (F + q.z + D * CELL / 2);
    return { q.x * s, ey + (q.y - ey) * s };
}

static std::vector<Face> makeFaces(std::string const& m, int view, int angle, int p, float ey) {
    auto full = [&](int i, int j, int k) {
        return i >= 0 && j >= 0 && k >= 0 && i < W && j < H && k < D && m[i + W * (j + H * k)] == '1';
    };
    V3 cam = { 0, ey, -600.f / p - D * CELL / 2 };
    auto dist = [&](V3 q) {
        q = rot(q, view, angle);
        float x = q.x - cam.x, y = q.y - cam.y, z = q.z - cam.z;
        return x * x + y * y + z * z;
    };
    std::vector<Face> out;
    for (int k = 0; k < D; k++) for (int j = 0; j < H; j++) for (int i = 0; i < W; i++) {
        if (!full(i, j, k)) continue;
        V3 lo = corner(vid(i, j, k));
        float voxel = dist({ lo.x + CELL / 2, lo.y + CELL / 2, lo.z + CELL / 2 });
        auto add = [&](int a, int b, int c, int d, int kind, V3 n) {
            if (rot(n, view, angle).z > 0.01f) return;  // turned away from the viewer
            V3 mid = { 0, 0, 0 };
            for (int v : { a, b, c, d }) {
                V3 q = corner(v);
                mid.x += q.x / 4; mid.y += q.y / 4; mid.z += q.z / 4;
            }
            out.push_back({ {a, b, c, d}, kind, voxel, dist(mid) });
        };
        for (int side = 0; side < 2; side++) {
            int x = i + side, y = j + side;
            float dir = side ? 1.f : -1.f;
            if (!full(i + (side ? 1 : -1), j, k))
                add(vid(x,j,k), vid(x,j,k+1), vid(x,j+1,k), vid(x,j+1,k+1), 1, { dir, 0, 0 });
            if (!full(i, j + (side ? 1 : -1), k))
                add(vid(i,y,k), vid(i+1,y,k), vid(i,y,k+1), vid(i+1,y,k+1), 2, { 0, dir, 0 });
        }
        if (!full(i, j, k - 1))
            add(vid(i,j,k), vid(i+1,j,k), vid(i,j+1,k), vid(i+1,j+1,k), 0, { 0, 0, -1 });
    }
    std::sort(out.begin(), out.end(), [](Face const& a, Face const& b) {  // far first
        long ka = std::lround(a.voxelDist), kb = std::lround(b.voxelDist);
        if (ka != kb) return ka > kb;
        return a.faceDist > b.faceDist;
    });
    return out;
}

class VoxelPopup : public geode::Popup {
    EditorUI* m_ui = nullptr;
    std::string m_model;
    int m_z = 0, m_p = 3, m_eye = 0, m_angle = 25, m_view = 6;
    float m_time = 1.f;
    CCLayerColor* m_cells[W * H];
    CCDrawNode* m_draw = nullptr;
    CCLabelBMFont* m_info = nullptr;
    CCMenu* m_menu = nullptr;

    void button(char const* text, float x, float y, std::function<void()> fn) {
        auto spr = ButtonSprite::create(text);
        spr->setScale(.5f);
        auto btn = CCMenuItemExt::createSpriteExtra(spr, [fn](CCMenuItemSpriteExtra*) { fn(); });
        btn->setPosition({ x, y });
        m_menu->addChild(btn);
    }

    void refresh() {
        for (int n = 0; n < W * H; n++) {
            bool on = m_model[n + W * H * m_z] == '1';
            m_cells[n]->setColor(on ? ccColor3B{ 80, 220, 255 } : ccColor3B{ 40, 40, 60 });
        }
        m_info->setString(fmt::format("Z {}/{} Persp {} Eye {} Angle {} Time {:.1f} View {}",
            m_z + 1, D, m_p, m_eye, m_angle, m_time, NAMES[m_view]).c_str());
        m_draw->clear();
        for (auto& f : makeFaces(m_model, m_view, m_angle, m_p, m_eye)) {
            CCPoint q[4];
            int order[4] = { 0, 1, 3, 2 };
            for (int n = 0; n < 4; n++) q[n] = project(f.v[order[n]], m_view, m_angle, m_p, m_eye) * .6f;
            float c = f.kind == 0 ? .9f : f.kind == 1 ? .55f : .75f;
            m_draw->drawPolygon(q, 4, { .3f * c, .7f * c, c, 1.f }, .3f, { 0, 0, 0, 1 });
        }
        Mod::get()->setSavedValue("model", m_model);
    }

    void build() {
        auto editor = m_ui->m_editorLayer;
        std::vector<Face> views[9];
        size_t slots = 0;
        for (int n = 0; n < 9; n++) {
            views[n] = makeFaces(m_model, n, m_angle, m_p, m_eye);
            slots = std::max(slots, views[n].size());
        }
        if (!slots) return;

        // remove the previous build from this editor session
        m_ui->deselectAll();
        for (auto& obj : s_built)
            if (obj->getParent()) editor->removeObject(obj, true);
        s_built.clear();

        std::set<int> used;
        for (auto obj : CCArrayExt<GameObject*>(editor->m_objects))
            if (obj->m_groups)
                for (int n = 0; n < obj->m_groupCount; n++) used.insert(obj->m_groups->at(n));
        int next = 1;
        auto freeGroup = [&] { while (used.count(next)) next++; used.insert(next); return next; };
        int root = freeGroup(), markers = freeGroup();
        int layers[D + 1];
        for (int& g : layers) g = freeGroup();

        auto win = CCDirector::get()->getWinSize();
        auto c = editor->m_objectLayer->convertToNodeSpace({ win.width / 2, win.height / 2 });
        float cx = std::max(std::round(c.x / CELL) * CELL, 900.f), cy = std::max(std::round(c.y / CELL) * CELL - 90.f, 120.f);
        float tx = cx - APPROACH - CAM_OFFSET;

        std::string data;
        auto put = [&](int id, float x, float y, std::string const& props, std::string const& groups = "") {
            data += fmt::format("1,{},2,{},3,{},57,{}{}{};", id, x, y, groups, root, props);
        };
        auto label = [&](float x, float y, std::string const& text) {
            put(914, x, y, fmt::format(",31,{},32,0.35", geode::utils::base64::encode(text)));
        };

        std::map<int, int> verts;
        for (auto& view : views) for (auto& f : view) for (int v : f.v) {
            if (verts.count(v)) continue;
            int g = verts[v] = freeGroup();
            auto pos = project(v, 4, m_angle, m_p, m_eye);
            put(914, cx + pos.x, cy + pos.y,
                fmt::format(",31,{},32,0.2", geode::utils::base64::encode("+")),
                fmt::format("{}.{}.{}.", g, layers[depthOf(v)], markers));
        }
        int viewGroup[9];
        for (int& g : viewGroup) g = freeGroup();
        int centerFaces = freeGroup();
        int colors[3][3] = { {90, 190, 255}, {50, 105, 145}, {70, 145, 200} };
        for (int n = 0; n < 3; n++)
            put(899, tx, cy + n * 30, fmt::format(",23,{},7,{},8,{},9,{},10,0",
                901 + n, colors[n][0], colors[n][1], colors[n][2]));
        label(tx, cy + 100, "COLORS");
        put(1007, tx, cy - 30, fmt::format(",10,0,35,0,51,{}", markers));

        // 3D-ness: one pair of move triggers per depth plane
        for (int k = 1; k <= D; k++) {
            float m = 1.f - persp(k, m_p), x = tx, y = cy + 140 + (k - 1) * 90.f;
            put(901, x, y, fmt::format(",10,0,51,{},28,{},29,0,393,1", layers[k], std::round(-APPROACH * m)));
            put(901, x, y + 30, fmt::format(",10,9999,51,{},141,1,142,1,143,{},144,{}", layers[k], m, m));
            label(x, y + 60, fmt::format("DEPTH {}", k));
        }

        // gradient "slots": slot N = N-th face from the back; unused slots collapse to a point
        auto gradients = [&](std::vector<Face> const& faces, float x0, float y0,
                             std::string const& props, std::string const& groups) {
            for (int n = 0; n < static_cast<int>(slots); n++) {
                int g[4], ch = 901;
                for (int& id : g) id = verts.begin()->second;
                if (n < static_cast<int>(faces.size())) {
                    for (int c = 0; c < 4; c++) g[c] = verts[faces[n].v[c]];
                    ch += faces[n].kind;
                }
                put(2903, x0 + (n % 10) * 30.f, y0 + (n / 10) * 30.f, fmt::format(
                    ",25,{},203,{},204,{},205,{},206,{},207,1,209,{},21,{},22,{}{}",
                    n + 1, g[0], g[1], g[2], g[3], n + 1, ch, ch, props), groups);
            }
        };
        gradients(views[4], tx - 360, cy + 150, "", "");
        label(tx - 225, cy + 120, fmt::format("FACES - ALL GROUP {}", root));

        // nine views: absolute "move to anchor" triggers, activated by Spawn on the view group
        for (int n = 0; n < 9; n++) {
            float bx = cx + 300 + n * 330.f, by = cy + 150;
            int count = 0, layer = 10 + n;
            auto group = fmt::format("{}.", viewGroup[n]);
            auto trigger = [&](int id, std::string const& props) {
                put(id, bx + (count % 10) * 30.f, by + (count / 10) * 30.f,
                    props + fmt::format(",62,1,87,1,20,{}", layer), group);
                count++;
            };
            for (auto& [v, vg] : verts) {
                int anchor = freeGroup();
                auto pos = project(v, n, m_angle, m_p, m_eye);
                put(914, cx + pos.x, cy + pos.y,
                    fmt::format(",31,{},32,0.1,20,{}", geode::utils::base64::encode("."), layer),
                    fmt::format("{}.{}.{}.", anchor, layers[depthOf(v)], markers));
                trigger(901, fmt::format(",10,{},30,1,51,{},71,{},100,1", m_time, vg, anchor));
            }
            for (int u = 0; u < 9; u++)
                if (u != n) trigger(1616, fmt::format(",51,{}", viewGroup[u]));
            float gy = by + (count / 10 + 2) * 30.f;
            if (n == 4) {  // hide side faces only after they have folded back
                trigger(1268, fmt::format(",51,{},63,{}", centerFaces, m_time));
                gradients(views[n], bx, gy, fmt::format(",62,1,87,1,20,{}", layer),
                          fmt::format("{}.", centerFaces));
            } else {
                gradients(views[n], bx, gy, fmt::format(",62,1,87,1,20,{}", layer), group);
            }
            label(bx + 135, by - 30, fmt::format("VIEW {} = GROUP {}", NAMES[n], viewGroup[n]));
        }
        if (next > 9999) {
            FLAlertLayer::create("3D", "Not enough free groups.", "OK")->show();
            return;
        }

        for (auto obj : CCArrayExt<GameObject*>(editor->createObjectsFromString(data, false, false)))
            s_built.push_back(obj);
        this->onClose(nullptr);
    }

    bool init(EditorUI* ui) {
        if (!Popup::init(440.f, 290.f)) return false;
        m_ui = ui;
        this->setTitle("3D Builder");
        m_model = Mod::get()->getSavedValue<std::string>("model");
        if (m_model.size() != W * H * D) m_model = std::string(W * H * D, '0');

        m_menu = CCMenu::create();
        m_menu->setPosition({ 0, 0 });
        m_mainLayer->addChild(m_menu);
        for (int n = 0; n < W * H; n++) {
            auto cell = m_cells[n] = CCLayerColor::create({ 40, 40, 60, 255 }, 21, 21);
            cell->ignoreAnchorPointForPosition(false);  // keep the square inside its hitbox
            auto btn = CCMenuItemExt::createSpriteExtra(cell, [this, n](CCMenuItemSpriteExtra*) {
                char& v = m_model[n + W * H * m_z];
                v = v == '1' ? '0' : '1';
                refresh();
            });
            btn->setPosition({ 30.f + (n % W) * 23.f, 100.f + (n / W) * 23.f });
            m_menu->addChild(btn);
        }
        m_draw = CCDrawNode::create();
        m_draw->setPosition({ 325, 160 });
        m_mainLayer->addChild(m_draw);
        m_info = CCLabelBMFont::create("", "bigFont.fnt");
        m_info->setScale(.28f);
        m_info->setPosition({ 220, 252 });
        m_mainLayer->addChild(m_info);

        button("Z-", 40, 70, [this] { m_z = (m_z + D - 1) % D; refresh(); });
        button("Z+", 85, 70, [this] { m_z = (m_z + 1) % D; refresh(); });
        button("Clear", 150, 70, [this] { m_model.assign(W * H * D, '0'); refresh(); });
        button("P-", 40, 45, [this] { m_p = std::max(1, m_p - 1); refresh(); });
        button("P+", 80, 45, [this] { m_p = std::min(8, m_p + 1); refresh(); });
        button("Eye-", 130, 45, [this] { m_eye -= 30; refresh(); });
        button("Eye+", 185, 45, [this] { m_eye += 30; refresh(); });
        button("Ang-", 40, 20, [this] { m_angle = std::max(10, m_angle - 5); refresh(); });
        button("Ang+", 90, 20, [this] { m_angle = std::min(40, m_angle + 5); refresh(); });
        button("T-", 140, 20, [this] { m_time = std::max(.5f, m_time - .5f); refresh(); });
        button("T+", 180, 20, [this] { m_time = std::min(5.f, m_time + .5f); refresh(); });
        button("Left", 260, 60, [this] { if (m_view % 3 > 0) m_view--; refresh(); });
        button("Right", 310, 60, [this] { if (m_view % 3 < 2) m_view++; refresh(); });
        button("Up", 360, 60, [this] { if (m_view < 6) m_view += 3; refresh(); });
        button("Down", 405, 60, [this] { if (m_view > 2) m_view -= 3; refresh(); });
        button("Build", 325, 25, [this] { build(); });
        refresh();
        return true;
    }

public:
    static VoxelPopup* create(EditorUI* ui) {
        auto ret = new VoxelPopup;
        if (ret->init(ui)) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }
};

class $modify(Voxel3DEditorUI, EditorUI) {
    bool init(LevelEditorLayer* layer) {
        s_built.clear();
        if (!EditorUI::init(layer)) return false;
        if (auto menu = this->getChildByID("undo-menu")) {
            auto spr = ButtonSprite::create("3D");
            spr->setScale(.6f);
            menu->addChild(CCMenuItemExt::createSpriteExtra(spr, [this](CCMenuItemSpriteExtra*) {
                VoxelPopup::create(this)->show();
            }));
            menu->updateLayout();
        }
        return true;
    }
};
