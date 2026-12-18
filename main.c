// PRISM WARDEN - a tiny original first-person arena shooter made with raylib.
// Hold the neon arena against waves of floating "shards".
// Everything is drawn with raylib's built-in shapes; sounds are generated in code.

#include "raylib.h"
#include "raymath.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(PLATFORM_WEB)
#include <emscripten/emscripten.h>
#endif

// ---------------------------------------------------------------------------
// Tunables
// ---------------------------------------------------------------------------
#define SCREEN_W        1280
#define SCREEN_H        720
#define ARENA_HALF      20.0f     // arena is 40 x 40 units
#define PLAYER_RADIUS   0.4f
#define PLAYER_HEIGHT   1.8f
#define EYE_HEIGHT      1.6f
#define MOVE_SPEED      7.0f
#define JUMP_SPEED      6.6f
#define GRAVITY         18.0f
#define FIRE_DELAY      0.14f
#define MAX_HEALTH      100

#define MAX_BOXES       64
#define MAX_ENEMIES     64
#define MAX_PARTICLES   512
#define MAX_TRACERS     32

typedef enum { STATE_TITLE, STATE_PLAY, STATE_PAUSED, STATE_GAMEOVER } GameState;

typedef struct {
    Vector3 pos;      // centre
    Vector3 size;
    Color color;
} Box;

typedef struct {
    bool active;
    bool runner;      // small, fast variant
    Vector3 pos;      // centre of the body
    float radius;
    float speed;
    int hp;
    float hitFlash;
    float bob;        // bobbing phase
    float attackCooldown;
    Vector3 sidestep; // direction used briefly when blocked
    float sidestepTime;
    float spawnTime;  // grows in when spawning
} Enemy;

typedef struct {
    Vector3 pos, vel;
    float life, maxLife, size;
    Color color;
} Particle;

typedef struct {
    Vector3 a, b;
    float life;
} Tracer;

// ---------------------------------------------------------------------------
// Game data
// ---------------------------------------------------------------------------
static Box boxes[MAX_BOXES];
static int boxCount = 0;

static Enemy enemies[MAX_ENEMIES];
static Particle particles[MAX_PARTICLES];
static Tracer tracers[MAX_TRACERS];

static GameState state = STATE_TITLE;
static Vector3 playerPos;        // feet position
static float playerVelY;
static bool onGround;
static float yaw, pitch;
static int health;
static int score;
static int wave;
static int toSpawn;              // enemies still waiting to appear this wave
static float spawnTimer;
static float waveBreak;          // pause between waves
static float fireTimer;
static float recoil;
static float muzzleFlash;
static float hurtFlash;
static float bannerTime;         // "WAVE N" banner
static int kills;
static int ignoreMouseFrames;

static Sound sndShot, sndHit, sndKill, sndHurt;
static bool audioOk = false;
static bool playerMoving = false;
static float gameOverTime = 0;

// ---------------------------------------------------------------------------
// Device profile: chosen at start-up so the game suits a PC or a phone/tablet
// ---------------------------------------------------------------------------
typedef struct {
    bool mobile;
    const char *name;        // shown on the title screen
    const char *settings;    // short summary of what was configured
    float lookSens;          // radians per pixel of mouse / finger movement
    int targetFps;
    bool msaa;               // smooth edges (costs GPU time)
    int renderHeight;        // 0 = draw at full window size, else internal resolution
    float particleScale;     // fewer particles on phones
    float aimAssist;         // enemy hit-size multiplier
    float fov;
} DeviceProfile;

static const DeviceProfile PROFILE_PC = {
    false, "PC (mouse + keyboard)",
    "144 FPS cap, 4x anti-aliasing, full effects, no aim assist",
    0.0025f, 144, true, 0, 1.0f, 1.0f, 75.0f
};
static const DeviceProfile PROFILE_MOBILE = {
    true, "Mobile (touch screen)",
    "60 FPS cap, 720p render, light effects, touch controls, aim assist",
    0.0055f, 60, false, 720, 0.5f, 1.45f, 80.0f
};
static DeviceProfile dev;

#if defined(PLATFORM_WEB)
// In a browser: a touch screen plus a phone/tablet user agent means mobile
EM_JS(int, BrowserIsMobile, (void), {
    var ua = navigator.userAgent || "";
    var touch = (navigator.maxTouchPoints || 0) > 0;
    var ipadAsMac = /Macintosh/.test(ua) && (navigator.maxTouchPoints || 0) > 1;
    return ((touch && /Android|iPhone|iPad|iPod|Mobile|Silk|Kindle/i.test(ua)) || ipadAsMac) ? 1 : 0;
});
#endif

// Work out which kind of device we are running on.
// "--mobile" or "--pc" on the command line overrides it (handy for testing).
static bool DetectMobile(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--mobile") == 0) return true;
        if (strcmp(argv[i], "--pc") == 0) return false;
    }
#if defined(PLATFORM_ANDROID)
    return true;
#elif defined(PLATFORM_WEB)
    return BrowserIsMobile() != 0;
#else
    return false;              // a desktop build is running on a computer
#endif
}

// On mobile the game draws into a smaller canvas that is scaled up to the screen.
static RenderTexture2D canvas = { 0 };
static RenderTexture2D gunLayer = { 0 };
static bool useCanvas = false;

static int ViewW(void) { return useCanvas ? canvas.texture.width : GetScreenWidth(); }
static int ViewH(void) { return useCanvas ? canvas.texture.height : GetScreenHeight(); }

// Convert a window position (mouse / finger) into canvas coordinates
static Vector2 ToView(Vector2 p) {
    if (!useCanvas) return p;
    return (Vector2){ p.x * ViewW() / (float)GetScreenWidth(), p.y * ViewH() / (float)GetScreenHeight() };
}

static void CaptureMouse(void) { if (!dev.mobile) DisableCursor(); ignoreMouseFrames = 3; }
static void ReleaseMouse(void) { if (!dev.mobile) EnableCursor(); }

// Make sure the off-screen images match the window size (it can be resized)
static void EnsureLayers(void) {
    if (dev.renderHeight > 0 && GetScreenHeight() > 0) {
        int h = dev.renderHeight;
        int w = (int)((float)h * GetScreenWidth() / GetScreenHeight());
        if (!useCanvas || canvas.texture.width != w || canvas.texture.height != h) {
            if (useCanvas) UnloadRenderTexture(canvas);
            canvas = LoadRenderTexture(w, h);
            SetTextureFilter(canvas.texture, TEXTURE_FILTER_BILINEAR);
            useCanvas = true;
        }
    }
    int gw = ViewW(), gh = ViewH();
    if (gunLayer.id == 0 || gunLayer.texture.width != gw || gunLayer.texture.height != gh) {
        if (gunLayer.id != 0) UnloadRenderTexture(gunLayer);
        gunLayer = LoadRenderTexture(gw, gh);
    }
}

// ---------------------------------------------------------------------------
// Touch controls (mobile): left thumb = move stick, right thumb = look,
// FIRE and JUMP buttons on the right, pause button top-right.
// ---------------------------------------------------------------------------
typedef enum { TOUCH_NONE, TOUCH_MOVE, TOUCH_LOOK, TOUCH_FIRE, TOUCH_JUMP, TOUCH_PAUSE } TouchRole;
typedef struct { int id; TouchRole role; Vector2 start, last; bool seen; } TrackedTouch;
#define MAX_TOUCH 10
#define JOY_R     90.0f
#define FIRE_R    80.0f
#define JUMP_R    55.0f

static TrackedTouch touches[MAX_TOUCH];
static Vector2 touchMove;          // stick: x = strafe right, y = forward, each -1..1
static Vector2 touchLook;          // finger movement this frame, in pixels
static bool touchFire, touchJumpPressed, touchPausePressed;

static Vector2 JoyHome(void)      { return (Vector2){ 170, ViewH() - 160.0f }; }
static Vector2 FirePos(void)      { return (Vector2){ ViewW() - 150.0f, ViewH() - 170.0f }; }
static Vector2 JumpPos(void)      { return (Vector2){ ViewW() - 300.0f, ViewH() - 100.0f }; }
static Rectangle PauseRect(void)  { return (Rectangle){ ViewW() - 86.0f, 14, 66, 54 }; }

static Vector3 GunMuzzleWorld(void);   // defined with the 3D gun below

static void ResetTouches(void) { memset(touches, 0, sizeof(touches)); }

static void UpdateTouchControls(void) {
    touchMove = (Vector2){ 0, 0 };
    touchLook = (Vector2){ 0, 0 };
    touchFire = touchJumpPressed = touchPausePressed = false;
    for (int i = 0; i < MAX_TOUCH; i++) touches[i].seen = false;

    // When testing mobile mode on a computer, the mouse acts as one finger
    int count = GetTouchPointCount();
    bool fake = (count == 0 && IsMouseButtonDown(MOUSE_BUTTON_LEFT));
    int n = fake ? 1 : (count > MAX_TOUCH ? MAX_TOUCH : count);

    for (int k = 0; k < n; k++) {
        int id = fake ? -100 : GetTouchPointId(k);
        Vector2 p = ToView(fake ? GetMousePosition() : GetTouchPosition(k));

        TrackedTouch *t = NULL;
        for (int i = 0; i < MAX_TOUCH; i++)
            if (touches[i].role != TOUCH_NONE && touches[i].id == id) { t = &touches[i]; break; }
        if (!t) {   // a new finger: decide what it controls from where it landed
            for (int i = 0; i < MAX_TOUCH; i++) if (touches[i].role == TOUCH_NONE) { t = &touches[i]; break; }
            if (!t) continue;
            t->id = id; t->start = p; t->last = p;
            if (CheckCollisionPointRec(p, PauseRect()))           { t->role = TOUCH_PAUSE; touchPausePressed = true; }
            else if (Vector2Distance(p, FirePos()) < FIRE_R * 1.25f) t->role = TOUCH_FIRE;
            else if (Vector2Distance(p, JumpPos()) < JUMP_R * 1.3f) { t->role = TOUCH_JUMP; touchJumpPressed = true; }
            else if (p.x < ViewW() * 0.4f)                         t->role = TOUCH_MOVE;
            else                                                    t->role = TOUCH_LOOK;
        }
        t->seen = true;

        // FIRE also lets you aim by sliding your thumb, like most mobile shooters
        if (t->role == TOUCH_LOOK || t->role == TOUCH_FIRE) touchLook = Vector2Add(touchLook, Vector2Subtract(p, t->last));
        if (t->role == TOUCH_FIRE) touchFire = true;
        if (t->role == TOUCH_MOVE) {
            Vector2 d = Vector2Subtract(p, t->start);
            float len = Vector2Length(d);
            if (len > JOY_R) {          // the stick base follows your thumb
                t->start = Vector2Add(t->start, Vector2Scale(d, (len - JOY_R) / len));
                d = Vector2Subtract(p, t->start);
            }
            Vector2 m = { d.x / JOY_R, -d.y / JOY_R };
            if (Vector2Length(m) > 0.12f) touchMove = m;
        }
        t->last = p;
    }
    for (int i = 0; i < MAX_TOUCH; i++) if (!touches[i].seen) touches[i].role = TOUCH_NONE;
}

static void DrawTouchControls(void) {
    // Move stick
    Vector2 base = JoyHome(), knob = JoyHome();
    bool active = false;
    for (int i = 0; i < MAX_TOUCH; i++) if (touches[i].role == TOUCH_MOVE) {
        base = touches[i].start; knob = touches[i].last; active = true;
        Vector2 d = Vector2Subtract(knob, base);
        if (Vector2Length(d) > JOY_R) knob = Vector2Add(base, Vector2Scale(Vector2Normalize(d), JOY_R));
    }
    DrawCircleV(base, JOY_R, Fade(WHITE, active ? 0.15f : 0.08f));
    DrawCircleLinesV(base, JOY_R, Fade((Color){ 120, 220, 255, 255 }, 0.6f));
    DrawCircleV(knob, 38, Fade((Color){ 120, 220, 255, 255 }, active ? 0.7f : 0.35f));
    if (!active) DrawText("MOVE", (int)base.x - MeasureText("MOVE", 18) / 2, (int)base.y + (int)JOY_R + 8, 18, Fade(WHITE, 0.5f));

    bool firing = false, jumping = false;
    for (int i = 0; i < MAX_TOUCH; i++) {
        if (touches[i].role == TOUCH_FIRE) firing = true;
        if (touches[i].role == TOUCH_JUMP) jumping = true;
    }
    Vector2 f = FirePos(), j = JumpPos();
    DrawCircleV(f, FIRE_R, Fade((Color){ 255, 120, 80, 255 }, firing ? 0.75f : 0.4f));
    DrawCircleLinesV(f, FIRE_R, (Color){ 255, 200, 150, 255 });
    DrawText("FIRE", (int)f.x - MeasureText("FIRE", 28) / 2, (int)f.y - 14, 28, WHITE);
    DrawCircleV(j, JUMP_R, Fade((Color){ 120, 220, 255, 255 }, jumping ? 0.75f : 0.35f));
    DrawCircleLinesV(j, JUMP_R, (Color){ 180, 240, 255, 255 });
    DrawText("JUMP", (int)j.x - MeasureText("JUMP", 20) / 2, (int)j.y - 10, 20, WHITE);

    Rectangle pr = PauseRect();
    DrawRectangleRounded(pr, 0.3f, 6, Fade(BLACK, 0.4f));
    DrawRectangle((int)(pr.x + 22), (int)(pr.y + 13), 8, 28, WHITE);
    DrawRectangle((int)(pr.x + 37), (int)(pr.y + 13), 8, 28, WHITE);

    if (touchMove.x == 0 && touchMove.y == 0 && !active)
        DrawText("Drag right side to look", ViewW() / 2 + 40, ViewH() - 40, 18, Fade(WHITE, 0.4f));
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static float Randf(float a, float b) { return a + (b - a) * (GetRandomValue(0, 10000) / 10000.0f); }

static BoundingBox BoxBounds(const Box *b) {
    Vector3 h = Vector3Scale(b->size, 0.5f);
    return (BoundingBox){ Vector3Subtract(b->pos, h), Vector3Add(b->pos, h) };
}

static BoundingBox PlayerBounds(Vector3 feet) {
    return (BoundingBox){
        { feet.x - PLAYER_RADIUS, feet.y,                 feet.z - PLAYER_RADIUS },
        { feet.x + PLAYER_RADIUS, feet.y + PLAYER_HEIGHT, feet.z + PLAYER_RADIUS }
    };
}

// Returns index of a box overlapping bb, or -1.
static int HitsWorld(BoundingBox bb) {
    for (int i = 0; i < boxCount; i++)
        if (CheckCollisionBoxes(bb, BoxBounds(&boxes[i]))) return i;
    return -1;
}

static void AddBox(float x, float y, float z, float sx, float sy, float sz, Color c) {
    if (boxCount >= MAX_BOXES) return;
    boxes[boxCount++] = (Box){ { x, y + sy * 0.5f, z }, { sx, sy, sz }, c };   // y = bottom
}

static Vector3 Forward(void) {
    return (Vector3){ cosf(pitch) * sinf(yaw), sinf(pitch), cosf(pitch) * cosf(yaw) };
}

static Vector3 EyePos(void) { return (Vector3){ playerPos.x, playerPos.y + EYE_HEIGHT, playerPos.z }; }

static void SpawnParticles(Vector3 at, Color c, int count, float speed, float size) {
    count = (int)(count * dev.particleScale + 0.5f);
    if (count < 1) count = 1;
    for (int n = 0; n < count; n++) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            if (particles[i].life > 0) continue;
            Vector3 dir = Vector3Normalize((Vector3){ Randf(-1, 1), Randf(-0.3f, 1), Randf(-1, 1) });
            float life = Randf(0.3f, 0.8f);
            particles[i] = (Particle){ at, Vector3Scale(dir, Randf(0.3f, 1.0f) * speed), life, life,
                                       size * Randf(0.6f, 1.2f), c };
            break;
        }
    }
}

static void AddTracer(Vector3 a, Vector3 b) {
    for (int i = 0; i < MAX_TRACERS; i++)
        if (tracers[i].life <= 0) { tracers[i] = (Tracer){ a, b, 0.09f }; return; }
}

static void Play(Sound s) { if (audioOk) PlaySound(s); }

// Build a short sound from a formula so the game needs no audio files.
typedef float (*SynthFn)(float t, float dur);
static Sound MakeSound(float dur, SynthFn fn) {
    int rate = 22050, frames = (int)(dur * rate);
    short *data = (short *)malloc(sizeof(short) * frames);
    for (int i = 0; i < frames; i++) {
        float v = fn((float)i / rate, dur);
        data[i] = (short)(Clamp(v, -1.0f, 1.0f) * 32000);
    }
    Wave w = { .frameCount = (unsigned int)frames, .sampleRate = (unsigned int)rate,
               .sampleSize = 16, .channels = 1, .data = data };
    Sound s = LoadSoundFromWave(w);
    UnloadWave(w);
    return s;
}
static float Noise(void) { return Randf(-1, 1); }
static float SynShot(float t, float d) { float e = 1 - t / d; return (Noise() * 0.6f + sinf(t * 900 * (1 - t * 3)) * 0.4f) * e * e * 0.6f; }
static float SynHit(float t, float d)  { float e = 1 - t / d; return sinf(t * 2 * PI * (1400 - t * 4000)) * e * 0.35f; }
static float SynKill(float t, float d) { float e = 1 - t / d; return (sinf(t * 2 * PI * (300 + t * 1800)) * 0.5f + Noise() * 0.3f) * e * 0.5f; }
static float SynHurt(float t, float d) { float e = 1 - t / d; return (sinf(t * 2 * PI * 110) > 0 ? 0.4f : -0.4f) * e; }

// ---------------------------------------------------------------------------
// Arena
// ---------------------------------------------------------------------------
static void BuildArena(void) {
    boxCount = 0;
    Color wall = (Color){ 40, 46, 70, 255 };
    float H = ARENA_HALF, wh = 4.0f, t = 1.0f;
    AddBox(0, 0, -H - t / 2, H * 2 + t * 2, wh, t, wall);
    AddBox(0, 0,  H + t / 2, H * 2 + t * 2, wh, t, wall);
    AddBox(-H - t / 2, 0, 0, t, wh, H * 2, wall);
    AddBox( H + t / 2, 0, 0, t, wh, H * 2, wall);

    // Centre dais you can jump onto
    AddBox(0, 0, 0, 6, 0.9f, 6, (Color){ 70, 60, 110, 255 });

    // Four tall pillars
    Color pillar = (Color){ 60, 80, 120, 255 };
    AddBox(-9, 0, -9, 1.6f, 6, 1.6f, pillar);
    AddBox( 9, 0, -9, 1.6f, 6, 1.6f, pillar);
    AddBox(-9, 0,  9, 1.6f, 6, 1.6f, pillar);
    AddBox( 9, 0,  9, 1.6f, 6, 1.6f, pillar);

    // Low crates for cover
    Color crate = (Color){ 150, 95, 55, 255 };
    AddBox(-14, 0, 0, 2, 1, 4, crate);
    AddBox( 14, 0, 0, 2, 1, 4, crate);
    AddBox(0, 0, -14, 4, 1, 2, crate);
    AddBox(0, 0,  14, 4, 1, 2, crate);
    AddBox(-5, 0, 12, 1.5f, 1.5f, 1.5f, crate);
    AddBox( 6, 0, -12, 1.5f, 1.5f, 1.5f, crate);
    AddBox(12, 0, 6, 1.5f, 1.5f, 1.5f, crate);
    AddBox(-12, 0, -6, 1.5f, 1.5f, 1.5f, crate);

    // A couple of wall segments
    Color seg = (Color){ 55, 110, 120, 255 };
    AddBox(-15, 0, 13, 6, 2.5f, 0.8f, seg);
    AddBox( 15, 0, -13, 6, 2.5f, 0.8f, seg);
}

// ---------------------------------------------------------------------------
// Waves & enemies
// ---------------------------------------------------------------------------
static void StartWave(int n) {
    wave = n;
    toSpawn = 3 + n * 2;
    spawnTimer = 0.5f;
    bannerTime = 2.0f;
}

static void SpawnEnemy(void) {
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (enemies[i].active) continue;
        Enemy *e = &enemies[i];
        memset(e, 0, sizeof(*e));
        e->runner = (wave >= 2) && GetRandomValue(0, 100) < 30;
        e->radius = e->runner ? 0.4f : 0.65f;
        e->hp = e->runner ? 1 : 3 + wave / 4;
        e->speed = e->runner ? 5.0f + wave * 0.15f : 2.4f + wave * 0.2f;
        e->bob = Randf(0, 6.28f);
        e->spawnTime = 0.6f;
        // Find a spot near the edge, away from the player and not inside anything
        for (int tries = 0; tries < 50; tries++) {
            float a = Randf(0, 2 * PI);
            Vector3 p = { sinf(a) * 17.5f, 1.2f, cosf(a) * 17.5f };
            p.x = Clamp(p.x, -18.5f, 18.5f);
            p.z = Clamp(p.z, -18.5f, 18.5f);
            BoundingBox bb = { Vector3SubtractValue(p, e->radius), Vector3AddValue(p, e->radius) };
            if (HitsWorld(bb) >= 0) continue;
            if (Vector3Distance(p, playerPos) < 10) continue;
            e->pos = p;
            e->active = true;
            SpawnParticles(p, (Color){ 255, 255, 255, 255 }, 14, 4, 0.12f);
            return;
        }
        return;
    }
}

static int AliveEnemies(void) {
    int n = 0;
    for (int i = 0; i < MAX_ENEMIES; i++) if (enemies[i].active) n++;
    return n;
}

static bool EnemyBlocked(Vector3 p, float r) {
    BoundingBox bb = { { p.x - r, p.y - r, p.z - r }, { p.x + r, p.y + r, p.z + r } };
    return HitsWorld(bb) >= 0;
}

static void UpdateEnemies(float dt) {
    Vector3 chest = { playerPos.x, playerPos.y + 1.0f, playerPos.z };
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &enemies[i];
        if (!e->active) continue;
        e->bob += dt * (e->runner ? 8 : 3);
        if (e->hitFlash > 0) e->hitFlash -= dt;
        if (e->attackCooldown > 0) e->attackCooldown -= dt;
        if (e->spawnTime > 0) { e->spawnTime -= dt; continue; }

        // Steer toward the player on the ground plane
        Vector3 to = Vector3Subtract(chest, e->pos);
        to.y = 0;
        Vector3 dir = Vector3Normalize(to);
        if (e->sidestepTime > 0) { e->sidestepTime -= dt; dir = e->sidestep; }

        // Push away from other enemies so they don't stack up
        for (int j = 0; j < MAX_ENEMIES; j++) {
            if (j == i || !enemies[j].active) continue;
            Vector3 d = Vector3Subtract(e->pos, enemies[j].pos);
            d.y = 0;
            float dist = Vector3Length(d), minD = e->radius + enemies[j].radius + 0.2f;
            if (dist > 0.001f && dist < minD) dir = Vector3Add(dir, Vector3Scale(d, (minD - dist) / dist * 1.5f));
        }
        dir = Vector3Normalize(dir);

        Vector3 step = Vector3Scale(dir, e->speed * dt);
        Vector3 np = e->pos;
        bool blocked = false;
        np.x += step.x; if (EnemyBlocked(np, e->radius)) { np.x = e->pos.x; blocked = true; }
        np.z += step.z; if (EnemyBlocked(np, e->radius)) { np.z = e->pos.z; blocked = true; }
        if (blocked && e->sidestepTime <= 0 && Vector3Length(Vector3Subtract(np, e->pos)) < e->speed * dt * 0.3f) {
            // Stuck against something: slide sideways for a moment
            float s = GetRandomValue(0, 1) ? 1.0f : -1.0f;
            e->sidestep = (Vector3){ -dir.z * s, 0, dir.x * s };
            e->sidestepTime = 0.7f;
        }
        e->pos = np;

        // Float height: hover, and rise over the dais if the player is on it
        float targetY = (e->runner ? 1.0f : 1.3f) + sinf(e->bob) * 0.15f;
        if (playerPos.y > 0.5f) targetY += playerPos.y;
        float ny = e->pos.y + (targetY - e->pos.y) * Clamp(dt * 3, 0, 1);
        Vector3 vp = { e->pos.x, ny, e->pos.z };
        if (!EnemyBlocked(vp, e->radius)) e->pos.y = ny;

        // Contact damage
        Vector3 flat = Vector3Subtract(chest, e->pos);
        float horiz = sqrtf(flat.x * flat.x + flat.z * flat.z);
        if (horiz < e->radius + PLAYER_RADIUS + 0.15f && fabsf(flat.y) < 1.5f && e->attackCooldown <= 0) {
            int dmg = e->runner ? 8 : 12;
            health -= dmg;
            hurtFlash = 0.35f;
            e->attackCooldown = 0.8f;
            Play(sndHurt);
            // Knock the enemy back a little
            Vector3 back = Vector3Scale(Vector3Normalize((Vector3){ -flat.x, 0, -flat.z }), 1.2f);
            Vector3 kp = Vector3Add(e->pos, back);
            if (!EnemyBlocked(kp, e->radius)) e->pos = kp;
            if (health <= 0) { health = 0; state = STATE_GAMEOVER; gameOverTime = 0; ReleaseMouse(); }
        }
    }
}

// ---------------------------------------------------------------------------
// Player
// ---------------------------------------------------------------------------
static void ResetGame(void) {
    memset(enemies, 0, sizeof(enemies));
    memset(particles, 0, sizeof(particles));
    memset(tracers, 0, sizeof(tracers));
    playerPos = (Vector3){ 0, 0, 6.0f };
    playerVelY = 0;
    yaw = PI; pitch = -0.05f;
    health = MAX_HEALTH;
    score = 0; kills = 0;
    fireTimer = 0; recoil = 0; muzzleFlash = 0; hurtFlash = 0;
    waveBreak = 0;
    StartWave(1);
}

static void UpdatePlayer(float dt) {
    Vector2 md = dev.mobile ? touchLook : GetMouseDelta();
    if (ignoreMouseFrames > 0) { ignoreMouseFrames--; md = (Vector2){ 0, 0 }; }
    yaw -= md.x * dev.lookSens;
    pitch -= md.y * dev.lookSens;
    pitch = Clamp(pitch, -1.5f, 1.5f);

    Vector3 fwd = { sinf(yaw), 0, cosf(yaw) };
    Vector3 right = { -cosf(yaw), 0, sinf(yaw) };
    Vector3 move = { 0 };
    if (IsKeyDown(KEY_W)) move = Vector3Add(move, fwd);
    if (IsKeyDown(KEY_S)) move = Vector3Subtract(move, fwd);
    if (IsKeyDown(KEY_D)) move = Vector3Add(move, right);
    if (IsKeyDown(KEY_A)) move = Vector3Subtract(move, right);
    if (Vector3Length(move) > 0) move = Vector3Normalize(move);
    if (dev.mobile) {          // analog stick: push further to run faster
        move = Vector3Add(move, Vector3Add(Vector3Scale(fwd, touchMove.y), Vector3Scale(right, touchMove.x)));
        if (Vector3Length(move) > 1) move = Vector3Normalize(move);
    }
    playerMoving = Vector3Length(move) > 0.1f;
    move = Vector3Scale(move, MOVE_SPEED * dt);

    // Horizontal movement, one axis at a time so you slide along walls
    Vector3 p = playerPos;
    p.x += move.x; if (HitsWorld(PlayerBounds(p)) >= 0) p.x = playerPos.x;
    p.z += move.z; if (HitsWorld(PlayerBounds(p)) >= 0) p.z = playerPos.z;

    // Jumping and gravity
    if (onGround && (IsKeyPressed(KEY_SPACE) || touchJumpPressed)) { playerVelY = JUMP_SPEED; onGround = false; }
    playerVelY -= GRAVITY * dt;
    p.y += playerVelY * dt;
    onGround = false;
    int hit = HitsWorld(PlayerBounds(p));
    if (hit >= 0) {
        BoundingBox b = BoxBounds(&boxes[hit]);
        if (playerVelY < 0) { p.y = b.max.y; onGround = true; }
        else p.y = b.min.y - PLAYER_HEIGHT - 0.001f;
        playerVelY = 0;
    }
    if (p.y <= 0) { p.y = 0; playerVelY = 0; onGround = true; }
    playerPos = p;
}

static void Shoot(void) {
    fireTimer = FIRE_DELAY;
    recoil = 1.0f;
    muzzleFlash = 0.05f;
    Play(sndShot);

    Vector3 eye = EyePos(), fwd = Forward();
    Ray ray = { eye, fwd };
    float best = 120.0f;
    int target = -1;

    for (int i = 0; i < boxCount; i++) {
        RayCollision rc = GetRayCollisionBox(ray, BoxBounds(&boxes[i]));
        if (rc.hit && rc.distance < best) best = rc.distance;
    }
    if (fwd.y < -0.0001f) {                     // floor
        float d = -eye.y / fwd.y;
        if (d < best) best = d;
    }
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (!enemies[i].active) continue;
        RayCollision rc = GetRayCollisionSphere(ray, enemies[i].pos, enemies[i].radius * dev.aimAssist);
        if (rc.hit && rc.distance < best) { best = rc.distance; target = i; }
    }

    Vector3 hitPoint = Vector3Add(eye, Vector3Scale(fwd, best));
    Vector3 muzzle = GunMuzzleWorld();
    AddTracer(muzzle, hitPoint);

    if (target >= 0) {
        Enemy *e = &enemies[target];
        e->hp--;
        e->hitFlash = 0.1f;
        SpawnParticles(hitPoint, (Color){ 255, 230, 120, 255 }, 8, 5, 0.08f);
        if (e->hp <= 0) {
            e->active = false;
            score += e->runner ? 150 : 100;
            kills++;
            SpawnParticles(e->pos, e->runner ? (Color){ 255, 70, 110, 255 } : (Color){ 80, 240, 220, 255 },
                           40, 8, 0.15f);
            Play(sndKill);
        } else {
            Play(sndHit);
        }
    } else {
        SpawnParticles(hitPoint, (Color){ 200, 200, 255, 255 }, 6, 3, 0.06f);
    }
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
static void DrawWorld(void) {
    // Floor with a grid
    DrawPlane((Vector3){ 0, 0, 0 }, (Vector2){ ARENA_HALF * 2, ARENA_HALF * 2 }, (Color){ 22, 24, 38, 255 });
    for (int i = -20; i <= 20; i += 2) {
        Color c = (i == 0) ? (Color){ 90, 60, 160, 255 } : (Color){ 45, 50, 85, 255 };
        DrawLine3D((Vector3){ (float)i, 0.01f, -ARENA_HALF }, (Vector3){ (float)i, 0.01f, ARENA_HALF }, c);
        DrawLine3D((Vector3){ -ARENA_HALF, 0.01f, (float)i }, (Vector3){ ARENA_HALF, 0.01f, (float)i }, c);
    }

    for (int i = 0; i < boxCount; i++) {
        DrawCubeV(boxes[i].pos, boxes[i].size, boxes[i].color);
        DrawCubeWiresV(boxes[i].pos, Vector3AddValue(boxes[i].size, 0.01f), (Color){ 120, 220, 255, 120 });
    }

    // Glowing strip along the top of the outer walls
    float H = ARENA_HALF;
    Color glow = (Color){ 0, 220, 255, 255 };
    DrawLine3D((Vector3){ -H, 4, -H }, (Vector3){ H, 4, -H }, glow);
    DrawLine3D((Vector3){ -H, 4, H }, (Vector3){ H, 4, H }, glow);
    DrawLine3D((Vector3){ -H, 4, -H }, (Vector3){ -H, 4, H }, glow);
    DrawLine3D((Vector3){ H, 4, -H }, (Vector3){ H, 4, H }, glow);
}

static void DrawEnemies(void) {
    float time = (float)GetTime();
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &enemies[i];
        if (!e->active) continue;
        float scale = e->spawnTime > 0 ? 1.0f - e->spawnTime / 0.6f : 1.0f;
        float r = e->radius * scale;
        Color body = e->runner ? (Color){ 230, 50, 90, 255 } : (Color){ 30, 200, 180, 255 };
        if (e->hitFlash > 0) body = WHITE;

        DrawSphere(e->pos, r * 0.75f, body);
        DrawSphereWires(e->pos, r, 6, 8, Fade(body, 0.5f));

        // Orbiting prism shards
        for (int k = 0; k < 3; k++) {
            float a = time * (e->runner ? 6 : 2.5f) + k * 2.094f;
            Vector3 sp = { e->pos.x + cosf(a) * r * 1.4f, e->pos.y + sinf(a * 1.3f) * 0.2f, e->pos.z + sinf(a) * r * 1.4f };
            DrawCubeV(sp, (Vector3){ 0.14f, 0.14f, 0.14f }, (Color){ 255, 220, 120, 255 });
        }

        // Eye facing the player
        Vector3 toP = Vector3Normalize(Vector3Subtract(EyePos(), e->pos));
        DrawSphere(Vector3Add(e->pos, Vector3Scale(toP, r * 0.72f)), r * 0.22f, (Color){ 255, 250, 200, 255 });

        // Shadow on the floor
        DrawCylinder((Vector3){ e->pos.x, 0.02f, e->pos.z }, r * 0.8f, r * 0.8f, 0.01f, 12, (Color){ 0, 0, 0, 90 });
    }
}

static void DrawEffects(void) {
    for (int i = 0; i < MAX_TRACERS; i++) {
        if (tracers[i].life <= 0) continue;
        float a = tracers[i].life / 0.09f;
        DrawLine3D(tracers[i].a, tracers[i].b, Fade((Color){ 255, 240, 150, 255 }, a));
        Vector3 off = { 0, 0.01f, 0 };
        DrawLine3D(Vector3Add(tracers[i].a, off), Vector3Add(tracers[i].b, off), Fade((Color){ 255, 160, 60, 255 }, a));
        DrawSphere(tracers[i].b, 0.08f * a, Fade(WHITE, a));
    }
    for (int i = 0; i < MAX_PARTICLES; i++) {
        Particle *p = &particles[i];
        if (p->life <= 0) continue;
        float s = p->size * (p->life / p->maxLife);
        DrawCubeV(p->pos, (Vector3){ s, s, s }, p->color);
    }
}

// ---------------------------------------------------------------------------
// 3D gun. It is drawn in "view space": the camera sits at the origin looking
// down +Z, so a point is given as (right, up, forward) from your eyes.
// ---------------------------------------------------------------------------
static Vector3 GV(float r, float u, float f) { return (Vector3){ -r, u, f }; }   // screen-right is -X here
#define GS 0.6f   // overall gun size

// Where the gun sits, including walk bob and recoil kick
static Vector3 GunOrigin(void) {
    float t = (float)GetTime() * 9.0f;
    float bob = (playerMoving && onGround) ? 1.0f : 0.0f;
    return (Vector3){ 0.17f + sinf(t) * 0.008f * bob,
                      -0.15f - fabsf(cosf(t)) * 0.008f * bob + recoil * 0.008f,
                      0.40f - recoil * 0.045f };
}

// The muzzle tip in world space, so shot trails start right at the barrel
static Vector3 GunMuzzleWorld(void) {
    Vector3 fwd = Forward();
    Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, (Vector3){ 0, 1, 0 }));
    Vector3 up = Vector3CrossProduct(right, fwd);
    Vector3 o = GunOrigin();
    float r = o.x, u = o.y + 0.01f * GS, f = o.z + 0.43f * GS;
    return Vector3Add(EyePos(), Vector3Add(Vector3Scale(right, r), Vector3Add(Vector3Scale(up, u), Vector3Scale(fwd, f))));
}

static void GunBox(Vector3 o, float r, float u, float f, float sr, float su, float sf, Color c) {
    DrawCubeV(GV(o.x + r * GS, o.y + u * GS, o.z + f * GS), (Vector3){ sr * GS, su * GS, sf * GS }, c);
}
static void GunTube(Vector3 o, float f0, float f1, float rad, Color c) {
    DrawCylinderEx(GV(o.x, o.y + 0.01f * GS, o.z + f0 * GS), GV(o.x, o.y + 0.01f * GS, o.z + f1 * GS), rad * GS, rad * GS, 12, c);
}

static void DrawGun3D(void) {
    Vector3 o = GunOrigin();
    Color body   = (Color){ 58, 64, 96, 255 };
    Color shroud = (Color){ 84, 94, 136, 255 };
    Color dark   = (Color){ 36, 40, 60, 255 };
    Color glow   = (Color){ 0, 230, 255, 255 };
    Color cell   = (Color){ 255, 150, 60, 255 };

    GunBox(o, 0, 0, 0,            0.11f, 0.11f, 0.38f, body);     // receiver
    DrawCubeWiresV(GV(o.x, o.y, o.z), (Vector3){ 0.112f * GS, 0.112f * GS, 0.382f * GS }, Fade(glow, 0.35f));
    GunBox(o, 0, 0.07f, 0.03f,    0.08f, 0.04f, 0.30f, shroud);   // top shroud
    GunBox(o, -0.057f, 0.01f, 0.02f, 0.006f, 0.025f, 0.26f, glow); // glow strips
    GunBox(o,  0.057f, 0.01f, 0.02f, 0.006f, 0.025f, 0.26f, glow);
    GunBox(o, 0, 0.10f, -0.10f,   0.03f, 0.02f, 0.02f, glow);     // rear sight
    GunBox(o, 0, 0.10f, 0.15f,    0.012f, 0.03f, 0.012f, glow);   // front sight
    GunBox(o, 0, -0.11f, -0.08f,  0.07f, 0.14f, 0.08f, dark);     // grip
    GunBox(o, 0, -0.075f, 0.02f,  0.02f, 0.035f, 0.08f, dark);    // trigger guard
    GunBox(o, 0.064f, -0.01f, -0.08f, 0.03f, 0.06f, 0.10f, cell); // energy cell

    GunTube(o, 0.19f, 0.40f, 0.030f, dark);                       // barrel
    for (int i = 0; i < 3; i++) {                                 // glowing coils
        float f = 0.24f + i * 0.05f;
        float pulse = 0.6f + 0.4f * sinf((float)GetTime() * 6 + i);
        GunTube(o, f - 0.008f, f + 0.008f, 0.042f, Fade(glow, pulse));
    }
    GunTube(o, 0.40f, 0.43f, 0.038f, shroud);                     // muzzle cap

    if (muzzleFlash > 0) {
        Vector3 m = GV(o.x, o.y + 0.01f * GS, o.z + 0.47f * GS);
        DrawSphere(m, 0.06f * GS, Fade((Color){ 255, 210, 110, 255 }, 0.85f));
        DrawSphere(m, 0.035f * GS, WHITE);
    }
}

static void DrawHUD(void) {
    int w = ViewW(), h = ViewH();
    int cx = w / 2, cy = h / 2;

    // Crosshair (opens up a bit after each shot)
    int gap = 6 + (int)(recoil * 10);
    Color ch = (Color){ 230, 255, 255, 230 };
    DrawRectangle(cx - gap - 10, cy - 1, 10, 2, ch);
    DrawRectangle(cx + gap, cy - 1, 10, 2, ch);
    DrawRectangle(cx - 1, cy - gap - 10, 2, 10, ch);
    DrawRectangle(cx - 1, cy + gap, 2, 10, ch);
    DrawCircle(cx, cy, 1.5f, ch);

    // Health bar
    int hx = dev.mobile ? w / 2 - 152 : 24, hy = dev.mobile ? 16 : h - 54;   // keep clear of thumbs on mobile
    DrawRectangle(hx, hy, 304, 30, Fade(BLACK, 0.5f));
    float hp = (float)health / MAX_HEALTH;
    Color hc = hp > 0.5f ? (Color){ 60, 230, 160, 255 } : hp > 0.25f ? (Color){ 250, 200, 60, 255 } : (Color){ 240, 60, 70, 255 };
    DrawRectangle(hx + 2, hy + 2, (int)(300 * hp), 26, hc);
    DrawText(TextFormat("HEALTH  %d", health), hx + 10, hy + 6, 20, BLACK);

    // Score / wave
    DrawText(TextFormat("SCORE %06d", score), 24, 20, 28, WHITE);
    DrawText(TextFormat("WAVE %d", wave), 24, 54, 24, (Color){ 0, 230, 255, 255 });
    DrawText(TextFormat("SHARDS LEFT %d", AliveEnemies() + toSpawn), 24, 84, 20, (Color){ 200, 200, 230, 255 });

    if (bannerTime > 0) {
        const char *t = TextFormat("WAVE %d", wave);
        int tw = MeasureText(t, 60);
        DrawText(t, cx - tw / 2, cy - 140, 60, Fade((Color){ 0, 230, 255, 255 }, Clamp(bannerTime, 0, 1)));
    }
    if (waveBreak > 0) {
        const char *t = "WAVE CLEAR  +20 HEALTH";
        int tw = MeasureText(t, 30);
        DrawText(t, cx - tw / 2, cy - 90, 30, (Color){ 120, 255, 180, 255 });
    }

    // Red edges when hurt
    if (hurtFlash > 0) {
        Color r = Fade(RED, hurtFlash * 1.5f);
        DrawRectangleGradientV(0, 0, w, 120, r, BLANK);
        DrawRectangleGradientV(0, h - 120, w, 120, BLANK, r);
        DrawRectangleGradientH(0, 0, 140, h, r, BLANK);
        DrawRectangleGradientH(w - 140, 0, 140, h, BLANK, r);
    }
}

static void DrawCenteredText(const char *t, int y, int size, Color c) {
    DrawText(t, ViewW() / 2 - MeasureText(t, size) / 2, y, size, c);
}

// Pause menu buttons
static const char *pauseItems[] = { "RESUME", "RESTART", "QUIT" };
#define PAUSE_ITEMS 3
static int pauseSelected = 0;

static Rectangle PauseButton(int i) {
    float w = 320, h = 56;
    return (Rectangle){ ViewW() / 2 - w / 2, ViewH() / 2 - 40 + i * 72.0f, w, h };
}

// Returns which button was chosen this frame (-1 for none)
static int UpdatePauseMenu(void) {
    Vector2 m = ToView(GetMousePosition());
    for (int i = 0; i < PAUSE_ITEMS; i++) {
        if (CheckCollisionPointRec(m, PauseButton(i))) {
            pauseSelected = i;
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) return i;
        }
    }
    if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S)) pauseSelected = (pauseSelected + 1) % PAUSE_ITEMS;
    if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W)) pauseSelected = (pauseSelected + PAUSE_ITEMS - 1) % PAUSE_ITEMS;
    if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE)) return pauseSelected;
    if (IsKeyPressed(KEY_ESCAPE)) return 0;   // Esc again resumes
    if (IsKeyPressed(KEY_R)) return 1;
    if (IsKeyPressed(KEY_Q)) return 2;
    return -1;
}

static void DrawPauseMenu(void) {
    DrawRectangle(0, 0, ViewW(), ViewH(), Fade((Color){ 5, 5, 20, 255 }, 0.7f));
    DrawCenteredText("PAUSED", ViewH() / 2 - 150, 70, (Color){ 0, 230, 255, 255 });
    for (int i = 0; i < PAUSE_ITEMS; i++) {
        Rectangle r = PauseButton(i);
        bool sel = (i == pauseSelected);
        DrawRectangleRounded(r, 0.3f, 8, sel ? (Color){ 0, 180, 210, 255 } : (Color){ 40, 46, 70, 255 });
        DrawRectangleRoundedLines(r, 0.3f, 8, (Color){ 120, 220, 255, 255 });
        int tw = MeasureText(pauseItems[i], 30);
        DrawText(pauseItems[i], (int)(r.x + r.width / 2 - tw / 2), (int)(r.y + 13), 30, sel ? BLACK : WHITE);
    }
    if (!dev.mobile) DrawCenteredText("ESC resume   R restart   Q quit", ViewH() / 2 + 180, 20, (Color){ 200, 200, 230, 255 });
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
int main(int argc, char **argv) {
    // 1. Detect the device and pick matching settings
    dev = DetectMobile(argc, argv) ? PROFILE_MOBILE : PROFILE_PC;

    // Test helper: "--shot file.png" plays a few seconds by itself, saves a screenshot and exits
    const char *shotFile = NULL;
    for (int i = 1; i + 1 < argc; i++) if (strcmp(argv[i], "--shot") == 0) shotFile = argv[i + 1];
    int frameNo = 0;

    unsigned int flags = FLAG_VSYNC_HINT;
    if (dev.msaa) flags |= FLAG_MSAA_4X_HINT;
    if (!dev.mobile) flags |= FLAG_WINDOW_RESIZABLE;
    SetConfigFlags(flags);
#if defined(PLATFORM_ANDROID)
    InitWindow(0, 0, "Prism Warden");                        // full screen on phones
#else
    if (dev.mobile) InitWindow(1170, 540, "Prism Warden (mobile mode)");   // phone-shaped preview
    else InitWindow(SCREEN_W, SCREEN_H, "Prism Warden");
#endif
    SetTargetFPS(dev.targetFps);

    InitAudioDevice();
    audioOk = IsAudioDeviceReady();
    if (audioOk) {
        sndShot = MakeSound(0.12f, SynShot);
        sndHit  = MakeSound(0.08f, SynHit);
        sndKill = MakeSound(0.30f, SynKill);
        sndHurt = MakeSound(0.20f, SynHurt);
        SetSoundVolume(sndShot, 0.5f);
    }

    BuildArena();
    ResetGame();

    Camera3D cam = { 0 };
    cam.up = (Vector3){ 0, 1, 0 };
    cam.fovy = dev.fov;

    // Separate camera for the gun, fixed to your view
    Camera3D gunCam = { 0 };
    gunCam.target = (Vector3){ 0, 0, 1 };
    gunCam.up = (Vector3){ 0, 1, 0 };
    gunCam.fovy = dev.fov;
    gunCam.projection = CAMERA_PERSPECTIVE;
    cam.projection = CAMERA_PERSPECTIVE;

    SetExitKey(KEY_NULL);             // Esc is handled by the game (pause / quit)
    bool quit = false;

    if (shotFile) { ResetGame(); state = STATE_PLAY; }

    while (!quit && !WindowShouldClose()) {   // WindowShouldClose = window close button
        float dt = GetFrameTime();
        if (dt > 0.05f) dt = 0.05f;
        if (shotFile) {
            dt = 1.0f / 60.0f;
            frameNo++;
            if (frameNo == 175) Shoot();
            if (frameNo == 178) { TakeScreenshot(shotFile); quit = true; }
        }

        if (state == STATE_TITLE) {
            yaw += dt * 0.15f;         // slow look-around behind the title
            if (IsKeyPressed(KEY_ESCAPE)) quit = true;
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsKeyPressed(KEY_ENTER)) {
                ResetGame();
                ResetTouches();
                state = STATE_PLAY;
                CaptureMouse();
            }
        } else if (state == STATE_PLAY) {
            if (dev.mobile) UpdateTouchControls();
            // Esc, the pause button, phone Back, or switching away opens the pause menu
            if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACK) || touchPausePressed || (!IsWindowFocused() && !shotFile)) {
                state = STATE_PAUSED;
                pauseSelected = 0;
                ReleaseMouse();
            }

            if (state == STATE_PLAY) {
            UpdatePlayer(dt);
            fireTimer -= dt;
            bool wantFire = dev.mobile ? touchFire : (IsMouseButtonDown(MOUSE_BUTTON_LEFT) && IsCursorHidden());
            if (wantFire && fireTimer <= 0) Shoot();

            // Spawning and wave flow
            if (toSpawn > 0) {
                spawnTimer -= dt;
                if (spawnTimer <= 0) {
                    SpawnEnemy();
                    toSpawn--;
                    spawnTimer = Clamp(1.2f - wave * 0.08f, 0.35f, 1.2f);
                }
            } else if (AliveEnemies() == 0) {
                if (waveBreak <= 0) {
                    waveBreak = 2.5f;
                    health = (health + 20 > MAX_HEALTH) ? MAX_HEALTH : health + 20;
                } else {
                    waveBreak -= dt;
                    if (waveBreak <= 0) StartWave(wave + 1);
                }
            }
            UpdateEnemies(dt);
            }
        } else if (state == STATE_PAUSED) {
            int choice = UpdatePauseMenu();
            if (choice == 0) {                 // resume
                state = STATE_PLAY;
                ResetTouches();
                CaptureMouse();
                fireTimer = 0.25f;             // don't fire from the click that resumed
            } else if (choice == 1) {          // restart
                ResetGame();
                ResetTouches();
                state = STATE_PLAY;
                CaptureMouse();
                fireTimer = 0.25f;
            } else if (choice == 2) {
                quit = true;
            }
        } else if (state == STATE_GAMEOVER) {
            gameOverTime += dt;
            if (IsKeyPressed(KEY_ESCAPE)) quit = true;
            bool tapRestart = dev.mobile && gameOverTime > 1.0f && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
            if (IsKeyPressed(KEY_R) || tapRestart) {
                ResetGame();
                ResetTouches();
                state = STATE_PLAY;
                CaptureMouse();
            }
        }

        // Effects keep animating (frozen while paused)
        if (state == STATE_PAUSED) dt = 0;
        recoil = fmaxf(0, recoil - dt * 8);
        muzzleFlash -= dt;
        hurtFlash = fmaxf(0, hurtFlash - dt);
        bannerTime -= dt;
        for (int i = 0; i < MAX_TRACERS; i++) tracers[i].life -= dt;
        for (int i = 0; i < MAX_PARTICLES; i++) {
            Particle *p = &particles[i];
            if (p->life <= 0) continue;
            p->life -= dt;
            p->vel.y -= 9.0f * dt;
            p->pos = Vector3Add(p->pos, Vector3Scale(p->vel, dt));
            if (p->pos.y < 0.02f) { p->pos.y = 0.02f; p->vel.y *= -0.4f; p->vel.x *= 0.7f; p->vel.z *= 0.7f; }
        }

        // Camera follows the player's eyes
        cam.position = EyePos();
        cam.target = Vector3Add(cam.position, Forward());

        // 2. Draw. The gun goes into its own layer first so it never pokes into walls.
        EnsureLayers();
        bool showGun = (state == STATE_PLAY || state == STATE_PAUSED);
        if (showGun) {
            BeginTextureMode(gunLayer);
            ClearBackground(BLANK);
            BeginMode3D(gunCam);
                DrawGun3D();
            EndMode3D();
            EndTextureMode();
        }

        if (useCanvas) BeginTextureMode(canvas); else BeginDrawing();
        ClearBackground((Color){ 10, 10, 22, 255 });
        BeginMode3D(cam);
            DrawWorld();
            DrawEnemies();
            DrawEffects();
        EndMode3D();
        if (showGun)
            DrawTextureRec(gunLayer.texture, (Rectangle){ 0, 0, (float)gunLayer.texture.width, -(float)gunLayer.texture.height },
                           (Vector2){ 0, 0 }, WHITE);

        if (state == STATE_PLAY) {
            DrawHUD();
            if (dev.mobile) DrawTouchControls();
        } else if (state == STATE_PAUSED) {
            DrawHUD();
            DrawPauseMenu();
        } else if (state == STATE_TITLE) {
            DrawRectangle(0, 0, ViewW(), ViewH(), Fade(BLACK, 0.45f));
            int y = ViewH() / 2 - 160;
            DrawCenteredText("PRISM WARDEN", y, 80, (Color){ 0, 230, 255, 255 });
            DrawCenteredText("Hold the arena against the shard waves", y + 95, 24, (Color){ 220, 220, 255, 255 });
            DrawCenteredText(TextFormat("Device detected: %s", dev.name), y + 135, 22, (Color){ 120, 255, 180, 255 });
            DrawCenteredText(TextFormat("Settings: %s", dev.settings), y + 162, 18, (Color){ 180, 200, 220, 255 });
            if (dev.mobile) {
                DrawCenteredText("Left thumb: move   Right thumb: look   FIRE and JUMP buttons", y + 200, 22, WHITE);
                DrawCenteredText("Pause button: top right", y + 228, 22, WHITE);
                DrawCenteredText("Tap to start", y + 280, 32, (Color){ 255, 220, 120, 255 });
            } else {
                DrawCenteredText("WASD move   SPACE jump   MOUSE aim   LEFT CLICK shoot", y + 200, 22, WHITE);
                DrawCenteredText("ESC pause (in game) / quit (here)", y + 228, 22, WHITE);
                DrawCenteredText("Click to start", y + 280, 32, (Color){ 255, 220, 120, 255 });
            }
        } else {
            DrawRectangle(0, 0, ViewW(), ViewH(), Fade((Color){ 40, 0, 10, 255 }, 0.7f));
            int y = ViewH() / 2 - 130;
            DrawCenteredText("THE ARENA FELL", y, 70, (Color){ 255, 80, 100, 255 });
            DrawCenteredText(TextFormat("Score %d     Wave %d     Shards destroyed %d", score, wave, kills), y + 100, 28, WHITE);
            if (dev.mobile) {
                if (gameOverTime > 1.0f) DrawCenteredText("Tap to restart", y + 170, 32, (Color){ 255, 220, 120, 255 });
            } else {
                DrawCenteredText("Press R to restart   or   ESC to quit", y + 170, 28, (Color){ 255, 220, 120, 255 });
            }
        }
        if (!dev.mobile) DrawFPS(ViewW() - 90, 10);

        if (useCanvas) {   // scale the smaller canvas up to fill the screen
            EndTextureMode();
            BeginDrawing();
            ClearBackground(BLACK);
            DrawTexturePro(canvas.texture,
                           (Rectangle){ 0, 0, (float)canvas.texture.width, -(float)canvas.texture.height },
                           (Rectangle){ 0, 0, (float)GetScreenWidth(), (float)GetScreenHeight() },
                           (Vector2){ 0, 0 }, 0, WHITE);
            EndDrawing();
        } else {
            EndDrawing();
        }
    }

    if (audioOk) {
        UnloadSound(sndShot); UnloadSound(sndHit); UnloadSound(sndKill); UnloadSound(sndHurt);
        CloseAudioDevice();
    }
    if (gunLayer.id != 0) UnloadRenderTexture(gunLayer);
    if (useCanvas) UnloadRenderTexture(canvas);
    CloseWindow();
    return 0;
}
