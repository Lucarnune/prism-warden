// PRISM WARDEN - a tiny original first-person arena shooter made with raylib.
// Hold the neon arena against waves of floating "shards".
// Everything is drawn with raylib's built-in shapes; sounds are generated in code.

#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"
#include <math.h>
#include <stdio.h>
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

typedef enum { STATE_HOME, STATE_PLAY, STATE_PAUSED, STATE_GAMEOVER } GameState;

typedef enum { BOX_WALL, BOX_DAIS, BOX_PILLAR, BOX_CRATE, BOX_SEGMENT } BoxKind;

typedef struct {
    Vector3 pos;      // centre
    Vector3 size;
    Color color;
    BoxKind kind;     // decides the extra detail drawn on it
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

static GameState state = STATE_HOME;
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
static bool newBest = false;
static bool autoTest = false;      // true while the --shot test runs (ignores your mouse and keys)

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

static void AddBox(float x, float y, float z, float sx, float sy, float sz, Color c, BoxKind kind) {
    if (boxCount >= MAX_BOXES) return;
    boxes[boxCount++] = (Box){ { x, y + sy * 0.5f, z }, { sx, sy, sz }, c, kind };   // y = bottom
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
    Color wall = (Color){ 58, 64, 92, 255 };
    float H = ARENA_HALF, wh = 4.0f, t = 1.0f;
    AddBox(0, 0, -H - t / 2, H * 2 + t * 2, wh, t, wall, BOX_WALL);
    AddBox(0, 0,  H + t / 2, H * 2 + t * 2, wh, t, wall, BOX_WALL);
    AddBox(-H - t / 2, 0, 0, t, wh, H * 2, wall, BOX_WALL);
    AddBox( H + t / 2, 0, 0, t, wh, H * 2, wall, BOX_WALL);

    // Centre dais you can jump onto
    AddBox(0, 0, 0, 6, 0.9f, 6, (Color){ 86, 74, 132, 255 }, BOX_DAIS);

    // Four tall pillars
    Color pillar = (Color){ 78, 96, 140, 255 };
    AddBox(-9, 0, -9, 1.6f, 6, 1.6f, pillar, BOX_PILLAR);
    AddBox( 9, 0, -9, 1.6f, 6, 1.6f, pillar, BOX_PILLAR);
    AddBox(-9, 0,  9, 1.6f, 6, 1.6f, pillar, BOX_PILLAR);
    AddBox( 9, 0,  9, 1.6f, 6, 1.6f, pillar, BOX_PILLAR);

    // Low crates for cover
    Color crate = (Color){ 168, 112, 66, 255 };
    AddBox(-14, 0, 0, 2, 1, 4, crate, BOX_CRATE);
    AddBox( 14, 0, 0, 2, 1, 4, crate, BOX_CRATE);
    AddBox(0, 0, -14, 4, 1, 2, crate, BOX_CRATE);
    AddBox(0, 0,  14, 4, 1, 2, crate, BOX_CRATE);
    AddBox(-5, 0, 12, 1.5f, 1.5f, 1.5f, crate, BOX_CRATE);
    AddBox( 6, 0, -12, 1.5f, 1.5f, 1.5f, crate, BOX_CRATE);
    AddBox(12, 0, 6, 1.5f, 1.5f, 1.5f, crate, BOX_CRATE);
    AddBox(-12, 0, -6, 1.5f, 1.5f, 1.5f, crate, BOX_CRATE);

    // A couple of wall segments
    Color seg = (Color){ 64, 128, 138, 255 };
    AddBox(-15, 0, 13, 6, 2.5f, 0.8f, seg, BOX_SEGMENT);
    AddBox( 15, 0, -13, 6, 2.5f, 0.8f, seg, BOX_SEGMENT);
}

// ---------------------------------------------------------------------------
// Day / night cycle, lighting and sky
// ---------------------------------------------------------------------------
#define DAY_LENGTH 300.0f          // seconds for a full day in game
#define MAX_LIGHTS 8
#define EMISSIVE(c) ((Color){ (c).r, (c).g, (c).b, 254 })   // alpha 254 = "glows, ignore lighting"

typedef struct {
    Vector3 sunDir;                // direction towards the sun
    Vector3 lightDir, lightColor;  // the main light (sun by day, moon by night)
    Vector3 ambient;
    Vector3 skyTop, skyHorizon, sunColor;
    float day, night, twilight;    // 0..1 amounts
    float fogDensity;
    float lamps;                   // how bright the arena lamps are (on at night)
} SkyState;

static SkyState sky;
static float dayTime = 0.30f;      // 0 = midnight, 0.25 = sunrise, 0.5 = noon, 0.75 = sunset
static int setTimeMode = 0;        // 0 = cycle, 1 = always day, 2 = always night
static const char *timeModeNames[] = { "CYCLE", "DAY", "NIGHT" };
static bool wasNight = false;
static const char *skyBanner = NULL;
static float skyBannerTime = 0;

static Shader litShader, skyShader;
static bool shadersOk = false;
static int locLightDir, locLightColor, locAmbient, locFogColor, locFogDensity, locViewPos;
static int locNumLights, locLightPos, locLightCol, locLightRange;
static int locRes, locCamFwd, locCamRight, locCamUp, locTanHalf, locAspect;
static int locSunDir, locSkyTop, locSkyHor, locSunCol, locNight, locTime;

static int numLights = 0;
static Vector3 lightPos[MAX_LIGHTS], lightCol[MAX_LIGHTS];
static float lightRange[MAX_LIGHTS];

static Vector3 V3c(int r, int g, int b) { return (Vector3){ r / 255.0f, g / 255.0f, b / 255.0f }; }
static float Smooth(float a, float b, float x) { float t = Clamp((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
static Color ToColor(Vector3 v, float k) {
    return (Color){ (unsigned char)Clamp(v.x * k * 255, 0, 255), (unsigned char)Clamp(v.y * k * 255, 0, 255),
                    (unsigned char)Clamp(v.z * k * 255, 0, 255), 255 };
}

// Shaders are written once and adjusted for desktop OpenGL or phones/browsers (OpenGL ES)
#if defined(PLATFORM_ANDROID) || defined(PLATFORM_WEB)
#define GLSL_VS "#version 100\n#define IN attribute\n#define OUT varying\n"
#define GLSL_FS "#version 100\n#extension GL_OES_standard_derivatives : enable\n" \
                "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n" \
                "#define IN varying\n#define FRAG gl_FragColor\n"
#else
#define GLSL_VS "#version 330\n#define IN in\n#define OUT out\n"
#define GLSL_FS "#version 330\n#define IN in\nout vec4 outColor;\n#define FRAG outColor\n"
#endif

static const char *VS_BODY =
    "IN vec3 vertexPosition; IN vec4 vertexColor;\n"
    "uniform mat4 mvp;\n"
    "OUT vec3 fragPos; OUT vec4 fragColor;\n"
    "void main() { fragPos = vertexPosition; fragColor = vertexColor; gl_Position = mvp * vec4(vertexPosition, 1.0); }\n";

// Lighting: sun/moon + up to 8 point lights + fog. Faces get crisp low-poly shading.
static const char *LIT_FS_BODY =
    "IN vec3 fragPos; IN vec4 fragColor;\n"
    "uniform vec4 colDiffuse;\n"
    "uniform vec3 lightDir; uniform vec3 lightColor; uniform vec3 ambient;\n"
    "uniform vec3 fogColor; uniform float fogDensity; uniform vec3 viewPos;\n"
    "uniform int numLights; uniform vec3 lightPos[8]; uniform vec3 lightCol[8]; uniform float lightRange[8];\n"
    "void main() {\n"
    "  vec3 base = fragColor.rgb * colDiffuse.rgb;\n"
    "  float a = fragColor.a * colDiffuse.a;\n"
    "  vec3 col;\n"
    "  if (fragColor.a > 0.993 && fragColor.a < 0.999) { col = base * 1.15; a = colDiffuse.a; }\n"
    "  else {\n"
    "    vec3 n = normalize(cross(dFdx(fragPos), dFdy(fragPos)));\n"
    "    vec3 light = ambient * (0.8 + 0.2 * n.y);\n"
    "    light += lightColor * max(dot(n, lightDir), 0.0);\n"
    "    for (int i = 0; i < 8; i++) {\n"
    "      if (i >= numLights) break;\n"
    "      vec3 d = lightPos[i] - fragPos; float dist = length(d);\n"
    "      float att = clamp(1.0 - dist / lightRange[i], 0.0, 1.0); att *= att;\n"
    "      light += lightCol[i] * att * (0.3 + 0.7 * max(dot(n, d / max(dist, 0.001)), 0.0));\n"
    "    }\n"
    "    col = base * light;\n"
    "    vec3 v = normalize(viewPos - fragPos);\n"
    "    col += fogColor * pow(1.0 - max(dot(n, v), 0.0), 3.0) * 0.12;\n"
    "  }\n"
    "  float dist = length(viewPos - fragPos) * fogDensity;\n"
    "  col = mix(col, fogColor, clamp(1.0 - exp(-dist * dist), 0.0, 1.0));\n"
    "  FRAG = vec4(col, a);\n"
    "}\n";

// Sky: gradient, sun, moon, twinkling stars and drifting clouds
static const char *SKY_FS_BODY =
    "uniform vec2 resolution; uniform vec3 camFwd; uniform vec3 camRight; uniform vec3 camUp;\n"
    "uniform float tanHalf; uniform float aspect;\n"
    "uniform vec3 sunDir; uniform vec3 skyTop; uniform vec3 skyHorizon; uniform vec3 sunColor;\n"
    "uniform float night; uniform float time;\n"
    "float hash3(vec3 p) { return fract(sin(dot(p, vec3(12.9898, 78.233, 37.719))) * 43758.5453); }\n"
    "float hash2(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }\n"
    "float vnoise(vec2 p) { vec2 i = floor(p); vec2 f = fract(p); f = f * f * (3.0 - 2.0 * f);\n"
    "  return mix(mix(hash2(i), hash2(i + vec2(1.0, 0.0)), f.x), mix(hash2(i + vec2(0.0, 1.0)), hash2(i + vec2(1.0, 1.0)), f.x), f.y); }\n"
    "float fbm(vec2 p) { float v = 0.0; float amp = 0.5; for (int i = 0; i < 4; i++) { v += amp * vnoise(p); p *= 2.03; amp *= 0.5; } return v; }\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy / resolution * 2.0 - 1.0;\n"
    "  vec3 dir = normalize(camFwd + uv.x * aspect * tanHalf * camRight + uv.y * tanHalf * camUp);\n"
    "  float h = dir.y;\n"
    "  vec3 col = mix(skyHorizon, skyTop, pow(clamp(h, 0.0, 1.0), 0.55));\n"
    "  if (h < 0.0) col = mix(skyHorizon, skyHorizon * 0.5, clamp(-h * 4.0, 0.0, 1.0));\n"
    "  vec3 sp = dir * 220.0; float r = hash3(floor(sp));\n"
    "  float star = step(0.9965, r) * 1.6 * smoothstep(0.45, 0.0, length(fract(sp) - 0.5));\n"
    "  col += vec3(star * night * clamp(h * 4.0, 0.0, 1.0) * (0.6 + 0.4 * sin(time * 3.0 + r * 100.0)));\n"
    "  float s = dot(dir, sunDir);\n"
    "  col += sunColor * (smoothstep(0.9975, 0.9985, s) * 2.0 + pow(max(s, 0.0), 80.0) * 0.6 + pow(max(s, 0.0), 8.0) * 0.12);\n"
    "  float m = dot(dir, -sunDir);\n"
    "  col += vec3(0.85, 0.9, 1.0) * (smoothstep(0.9982, 0.9988, m) * 1.2 + pow(max(m, 0.0), 200.0) * 0.3) * night;\n"
    "  if (h > 0.0) {\n"
    "    vec2 cp = dir.xz / (h + 0.12) * 1.6 + vec2(time * 0.015, time * 0.006);\n"
    "    float c = smoothstep(0.5, 0.85, fbm(cp));\n"
    "    vec3 cloud = mix(vec3(0.12, 0.13, 0.2), mix(skyHorizon, vec3(1.0), 0.6), 1.0 - night * 0.85);\n"
    "    col = mix(col, cloud, c * clamp(h * 3.0, 0.0, 1.0) * 0.8);\n"
    "  }\n"
    "  FRAG = vec4(col, 1.0);\n"
    "}\n";

static void LoadGraphics(void) {
    char vs[2048], litFs[8192], skyFs[8192];
    snprintf(vs, sizeof(vs), "%s%s", GLSL_VS, VS_BODY);
    snprintf(litFs, sizeof(litFs), "%s%s", GLSL_FS, LIT_FS_BODY);
    snprintf(skyFs, sizeof(skyFs), "%s%s", GLSL_FS, SKY_FS_BODY);
    litShader = LoadShaderFromMemory(vs, litFs);
    skyShader = LoadShaderFromMemory(vs, skyFs);
    shadersOk = litShader.id != rlGetShaderIdDefault() && skyShader.id != rlGetShaderIdDefault();
    if (!shadersOk) { TraceLog(LOG_WARNING, "Prism Warden: lighting shaders unavailable, using simple colours"); return; }

    locLightDir = GetShaderLocation(litShader, "lightDir");
    locLightColor = GetShaderLocation(litShader, "lightColor");
    locAmbient = GetShaderLocation(litShader, "ambient");
    locFogColor = GetShaderLocation(litShader, "fogColor");
    locFogDensity = GetShaderLocation(litShader, "fogDensity");
    locViewPos = GetShaderLocation(litShader, "viewPos");
    locNumLights = GetShaderLocation(litShader, "numLights");
    locLightPos = GetShaderLocation(litShader, "lightPos");
    locLightCol = GetShaderLocation(litShader, "lightCol");
    locLightRange = GetShaderLocation(litShader, "lightRange");

    locRes = GetShaderLocation(skyShader, "resolution");
    locCamFwd = GetShaderLocation(skyShader, "camFwd");
    locCamRight = GetShaderLocation(skyShader, "camRight");
    locCamUp = GetShaderLocation(skyShader, "camUp");
    locTanHalf = GetShaderLocation(skyShader, "tanHalf");
    locAspect = GetShaderLocation(skyShader, "aspect");
    locSunDir = GetShaderLocation(skyShader, "sunDir");
    locSkyTop = GetShaderLocation(skyShader, "skyTop");
    locSkyHor = GetShaderLocation(skyShader, "skyHorizon");
    locSunCol = GetShaderLocation(skyShader, "sunColor");
    locNight = GetShaderLocation(skyShader, "night");
    locTime = GetShaderLocation(skyShader, "time");
}

static void UnloadGraphics(void) {
    if (!shadersOk) return;
    UnloadShader(litShader);
    UnloadShader(skyShader);
}

// Move the clock forward (or hold it, depending on the setting)
static void AdvanceTime(float dt, float dayLength) {
    if (setTimeMode == 1) dayTime = 0.42f;
    else if (setTimeMode == 2) dayTime = 0.98f;
    else dayTime = fmodf(dayTime + dt / dayLength, 1.0f);
}

// Work out sun position and all the colours for the current time of day
static void UpdateSky(void) {
    float a = (dayTime - 0.25f) * 2 * PI;
    Vector3 sd = Vector3Normalize((Vector3){ cosf(a), sinf(a), 0.35f });
    float e = sd.y;                                   // sun height: -1 below, +1 overhead
    sky.sunDir = sd;
    sky.day = Smooth(-0.05f, 0.3f, e);
    sky.night = Smooth(0.05f, -0.2f, e);
    sky.twilight = Clamp(1.0f - fabsf(e) / 0.28f, 0, 1);

    Vector3 top = Vector3Lerp(V3c(6, 9, 26), V3c(64, 132, 224), sky.day);
    sky.skyTop = Vector3Lerp(top, V3c(88, 72, 150), sky.twilight * 0.55f);
    Vector3 hor = Vector3Lerp(V3c(18, 22, 48), V3c(178, 212, 240), sky.day);
    sky.skyHorizon = Vector3Lerp(hor, V3c(250, 135, 85), sky.twilight * 0.75f);
    sky.sunColor = Vector3Lerp(V3c(255, 150, 90), V3c(255, 246, 225), sky.day);

    float sunI = Smooth(-0.04f, 0.2f, e);
    if (e > -0.02f) { sky.lightDir = sd; sky.lightColor = Vector3Scale(sky.sunColor, 0.95f * sunI); }
    else { sky.lightDir = Vector3Negate(sd); sky.lightColor = Vector3Scale(V3c(120, 150, 255), 0.30f * sky.night); }

    sky.ambient = Vector3Lerp(V3c(32, 38, 72), V3c(112, 122, 142), sky.day);
    sky.ambient = Vector3Lerp(sky.ambient, V3c(125, 88, 96), sky.twilight * 0.35f);
    sky.fogDensity = 0.016f + 0.010f * sky.night;
    sky.lamps = Smooth(0.12f, -0.05f, e);
}

// How strongly neon trims glow: subtle by day, bright at night
static float NeonLevel(void) { return 0.35f + 0.65f * Clamp(sky.night + sky.twilight * 0.5f, 0, 1); }

static void AddPointLight(Vector3 p, Vector3 c, float range) {
    if (numLights >= MAX_LIGHTS) return;
    lightPos[numLights] = p; lightCol[numLights] = c; lightRange[numLights] = range;
    numLights++;
}

static const Vector3 PILLAR_LAMPS[4] = { { -9, 6.45f, -9 }, { 9, 6.45f, -9 }, { -9, 6.45f, 9 }, { 9, 6.45f, 9 } };
static Vector3 LampColor(int i) { return (i % 2 == 0) ? V3c(80, 220, 255) : V3c(255, 90, 200); }
static Vector3 CrystalPos(void) { return (Vector3){ 0, 3.6f + sinf((float)GetTime() * 1.3f) * 0.25f, 0 }; }

static void BuildWorldLights(bool withMuzzle) {
    numLights = 0;
    if (sky.lamps > 0.01f)
        for (int i = 0; i < 4; i++) AddPointLight(PILLAR_LAMPS[i], Vector3Scale(LampColor(i), 1.6f * sky.lamps), 16.0f);
    AddPointLight(CrystalPos(), Vector3Scale(V3c(90, 220, 255), 0.5f + 0.9f * sky.night), 10.0f);
    if (withMuzzle && muzzleFlash > 0) AddPointLight(GunMuzzleWorld(), V3c(255, 200, 120), 9.0f);
}

static void SetLitUniforms(Vector3 lightDir, Vector3 lightColor, Vector3 ambient, Vector3 viewPos, float fogDensity) {
    SetShaderValue(litShader, locLightDir, &lightDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(litShader, locLightColor, &lightColor, SHADER_UNIFORM_VEC3);
    SetShaderValue(litShader, locAmbient, &ambient, SHADER_UNIFORM_VEC3);
    SetShaderValue(litShader, locFogColor, &sky.skyHorizon, SHADER_UNIFORM_VEC3);
    SetShaderValue(litShader, locFogDensity, &fogDensity, SHADER_UNIFORM_FLOAT);
    SetShaderValue(litShader, locViewPos, &viewPos, SHADER_UNIFORM_VEC3);
    SetShaderValue(litShader, locNumLights, &numLights, SHADER_UNIFORM_INT);
    if (numLights > 0) {
        SetShaderValueV(litShader, locLightPos, lightPos, SHADER_UNIFORM_VEC3, numLights);
        SetShaderValueV(litShader, locLightCol, lightCol, SHADER_UNIFORM_VEC3, numLights);
        SetShaderValueV(litShader, locLightRange, lightRange, SHADER_UNIFORM_FLOAT, numLights);
    }
}

static void BeginLit(Camera3D cam) {
    if (!shadersOk) return;
    SetLitUniforms(sky.lightDir, sky.lightColor, sky.ambient, cam.position, sky.fogDensity);
    BeginShaderMode(litShader);
}
static void EndLit(void) { if (shadersOk) EndShaderMode(); }

// The gun lives in its own "view space", so turn the sun direction into that space
static void BeginLitGun(Vector3 muzzleLocal) {
    if (!shadersOk) return;
    Vector3 fwd = Forward();
    Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, (Vector3){ 0, 1, 0 }));
    Vector3 up = Vector3CrossProduct(right, fwd);
    Vector3 L = sky.lightDir;
    Vector3 lg = { -Vector3DotProduct(L, right), Vector3DotProduct(L, up), Vector3DotProduct(L, fwd) };
    numLights = 0;
    if (muzzleFlash > 0) AddPointLight(muzzleLocal, Vector3Scale(V3c(255, 200, 120), 1.6f), 0.6f);
    Vector3 amb = Vector3AddValue(Vector3Scale(sky.ambient, 1.15f), 0.06f);
    SetLitUniforms(lg, sky.lightColor, amb, (Vector3){ 0, 0, 0 }, 0.0f);
    BeginShaderMode(litShader);
}

static void DrawSky(Camera3D cam, int w, int h) {
    if (!shadersOk) {
        DrawRectangleGradientV(0, 0, w, h, ToColor(sky.skyTop, 1), ToColor(sky.skyHorizon, 1));
        return;
    }
    Vector3 fwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, cam.up));
    Vector3 up = Vector3CrossProduct(right, fwd);
    Vector2 res = { (float)w, (float)h };
    float tanHalf = tanf(cam.fovy * DEG2RAD * 0.5f), aspect = (float)w / (float)h, t = (float)GetTime();
    SetShaderValue(skyShader, locRes, &res, SHADER_UNIFORM_VEC2);
    SetShaderValue(skyShader, locCamFwd, &fwd, SHADER_UNIFORM_VEC3);
    SetShaderValue(skyShader, locCamRight, &right, SHADER_UNIFORM_VEC3);
    SetShaderValue(skyShader, locCamUp, &up, SHADER_UNIFORM_VEC3);
    SetShaderValue(skyShader, locTanHalf, &tanHalf, SHADER_UNIFORM_FLOAT);
    SetShaderValue(skyShader, locAspect, &aspect, SHADER_UNIFORM_FLOAT);
    SetShaderValue(skyShader, locSunDir, &sky.sunDir, SHADER_UNIFORM_VEC3);
    SetShaderValue(skyShader, locSkyTop, &sky.skyTop, SHADER_UNIFORM_VEC3);
    SetShaderValue(skyShader, locSkyHor, &sky.skyHorizon, SHADER_UNIFORM_VEC3);
    SetShaderValue(skyShader, locSunCol, &sky.sunColor, SHADER_UNIFORM_VEC3);
    SetShaderValue(skyShader, locNight, &sky.night, SHADER_UNIFORM_FLOAT);
    SetShaderValue(skyShader, locTime, &t, SHADER_UNIFORM_FLOAT);
    BeginShaderMode(skyShader);
    DrawRectangle(0, 0, w, h, WHITE);
    EndShaderMode();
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

        Vector3 step = Vector3Scale(dir, e->speed * (1.0f + 0.12f * sky.night) * dt);   // a bit faster at night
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
    if (setTimeMode == 0) dayTime = 0.30f;      // every game starts in the morning
    UpdateSky();
    wasNight = sky.night > 0.5f;
    skyBannerTime = 0;
    gameOverTime = 0;
    newBest = false;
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
static void DrawLitBox(Vector3 c, Vector3 size, Color col) { DrawCubeV(c, size, col); }

// Extra detail on each kind of block (lit pass)
static void DrawBoxDetail(const Box *b, float neon) {
    Vector3 p = b->pos, sz = b->size;
    float bottom = p.y - sz.y / 2, top = p.y + sz.y / 2;
    Color dark = ColorBrightness(b->color, -0.35f);
    Color neonCyan = EMISSIVE(ColorLerp((Color){ 40, 90, 110, 255 }, (Color){ 0, 230, 255, 255 }, neon));
    switch (b->kind) {
    case BOX_WALL: {
        bool alongX = sz.x > sz.z;
        // which side faces into the arena
        float inward = alongX ? (p.z > 0 ? -1.0f : 1.0f) : (p.x > 0 ? -1.0f : 1.0f);
        float faceOff = (alongX ? sz.z : sz.x) / 2;
        Vector3 trimC = p, trimS = sz;
        trimC.y = bottom + 0.2f; trimS.y = 0.4f;
        if (alongX) trimS.z += 0.2f; else trimS.x += 0.2f;
        DrawLitBox(trimC, trimS, dark);                                    // base trim
        float len = alongX ? sz.x : sz.z;
        for (float t = -len / 2 + 2.5f; t < len / 2 - 1.0f; t += 5.0f) {   // pilasters
            Vector3 c = p, s = { 0.5f, sz.y, 0.5f };
            if (alongX) { c.x = t; c.z = p.z + inward * (faceOff + 0.12f); s.z = 0.25f; }
            else        { c.z = t; c.x = p.x + inward * (faceOff + 0.12f); s.x = 0.25f; }
            DrawLitBox(c, s, ColorBrightness(b->color, 0.12f));
        }
        Vector3 stripC = p, stripS = sz;                                    // glowing strip near the top
        stripC.y = top - 0.35f; stripS.y = 0.08f;
        if (alongX) { stripC.z = p.z + inward * (faceOff + 0.01f); stripS.z = 0.04f; }
        else        { stripC.x = p.x + inward * (faceOff + 0.01f); stripS.x = 0.04f; }
        DrawLitBox(stripC, stripS, neonCyan);
        break;
    }
    case BOX_PILLAR: {
        DrawLitBox((Vector3){ p.x, bottom + 0.25f, p.z }, (Vector3){ sz.x + 0.5f, 0.5f, sz.z + 0.5f }, dark);   // base
        DrawLitBox((Vector3){ p.x, top - 0.15f, p.z }, (Vector3){ sz.x + 0.35f, 0.3f, sz.z + 0.35f }, dark);    // cap
        DrawLitBox((Vector3){ p.x, p.y, p.z }, (Vector3){ sz.x + 0.04f, 0.1f, sz.z + 0.04f }, neonCyan);       // band
        break;
    }
    case BOX_CRATE: {
        for (int k = 0; k < 2; k++) {
            float y = bottom + sz.y * (k == 0 ? 0.22f : 0.78f);
            DrawLitBox((Vector3){ p.x, y, p.z }, (Vector3){ sz.x + 0.06f, 0.12f, sz.z + 0.06f }, ColorBrightness(b->color, -0.45f));
        }
        DrawLitBox((Vector3){ p.x, top + 0.01f, p.z }, (Vector3){ sz.x - 0.3f, 0.02f, sz.z - 0.3f }, ColorBrightness(b->color, 0.15f));
        break;
    }
    case BOX_DAIS: {
        DrawLitBox((Vector3){ p.x, top + 0.02f, p.z }, (Vector3){ sz.x - 0.6f, 0.04f, sz.z - 0.6f }, ColorBrightness(b->color, 0.18f));
        DrawLitBox((Vector3){ p.x, bottom + 0.15f, p.z }, (Vector3){ sz.x + 0.3f, 0.3f, sz.z + 0.3f }, dark);
        break;
    }
    case BOX_SEGMENT: {
        DrawLitBox((Vector3){ p.x, top + 0.04f, p.z }, (Vector3){ sz.x, 0.08f, sz.z + 0.1f }, neonCyan);
        break;
    }
    }
}

// The floating crystal "Prism" you are guarding, above the centre platform
static void DrawCrystalLit(void) {
    Vector3 c = CrystalPos();
    float spin = (float)GetTime() * 40.0f;
    rlPushMatrix();
    rlTranslatef(c.x, c.y, c.z);
    rlRotatef(spin, 0, 1, 0);
    Color crystal = (Color){ 150, 240, 255, 255 };
    DrawCylinderEx((Vector3){ 0, 0, 0 }, (Vector3){ 0, 1.0f, 0 }, 0.6f, 0.0f, 4, crystal);
    DrawCylinderEx((Vector3){ 0, 0, 0 }, (Vector3){ 0, -1.0f, 0 }, 0.6f, 0.0f, 4, ColorBrightness(crystal, -0.2f));
    rlPopMatrix();
}

static void DrawWorldLit(void) {
    // Floor tiles (a soft checkerboard)
    for (int x = -10; x < 10; x++) for (int z = -10; z < 10; z++) {
        Color tile = ((x + z) & 1) ? (Color){ 52, 56, 78, 255 } : (Color){ 46, 50, 70, 255 };
        DrawPlane((Vector3){ x * 2.0f + 1, 0, z * 2.0f + 1 }, (Vector2){ 2, 2 }, tile);
    }
    float neon = NeonLevel();
    for (int i = 0; i < boxCount; i++) {
        DrawCubeV(boxes[i].pos, boxes[i].size, boxes[i].color);
        DrawBoxDetail(&boxes[i], neon);
    }
    // Pillar lamps: dark by day, glowing at night
    for (int i = 0; i < 4; i++) {
        Color off = (Color){ 70, 74, 90, 255 };
        Color on = ToColor(LampColor(i), 1.0f);
        Color c = sky.lamps > 0.05f ? EMISSIVE(ColorLerp(off, on, sky.lamps)) : off;
        DrawCubeV(PILLAR_LAMPS[i], (Vector3){ 0.6f, 0.3f, 0.6f }, c);
    }
    DrawCrystalLit();
}

// Unlit glowing extras: grid lines, edges, lamp halos, crystal aura
static void DrawWorldGlow(void) {
    float neon = NeonLevel();
    Color grid = Fade((Color){ 90, 110, 190, 255 }, 0.18f + 0.35f * neon);
    Color mid = Fade((Color){ 160, 90, 255, 255 }, 0.3f + 0.5f * neon);
    for (int i = -20; i <= 20; i += 2) {
        Color c = (i == 0) ? mid : grid;
        DrawLine3D((Vector3){ (float)i, 0.012f, -ARENA_HALF }, (Vector3){ (float)i, 0.012f, ARENA_HALF }, c);
        DrawLine3D((Vector3){ -ARENA_HALF, 0.012f, (float)i }, (Vector3){ ARENA_HALF, 0.012f, (float)i }, c);
    }
    // Rings on the floor around the centre platform
    DrawCircle3D((Vector3){ 0, 0.015f, 0 }, 5.0f, (Vector3){ 1, 0, 0 }, 90, Fade((Color){ 255, 90, 200, 255 }, 0.3f + 0.6f * neon));
    DrawCircle3D((Vector3){ 0, 0.015f, 0 }, 5.4f, (Vector3){ 1, 0, 0 }, 90, Fade((Color){ 0, 230, 255, 255 }, 0.25f + 0.5f * neon));

    Color edge = Fade((Color){ 120, 220, 255, 255 }, 0.12f + 0.35f * neon);
    for (int i = 0; i < boxCount; i++)
        if (boxes[i].kind != BOX_WALL) DrawCubeWiresV(boxes[i].pos, Vector3AddValue(boxes[i].size, 0.02f), edge);

    // Neon line along the top of the outer walls
    float H = ARENA_HALF;
    Color glow = Fade((Color){ 0, 220, 255, 255 }, 0.4f + 0.6f * neon);
    DrawLine3D((Vector3){ -H, 4.02f, -H }, (Vector3){ H, 4.02f, -H }, glow);
    DrawLine3D((Vector3){ -H, 4.02f, H }, (Vector3){ H, 4.02f, H }, glow);
    DrawLine3D((Vector3){ -H, 4.02f, -H }, (Vector3){ -H, 4.02f, H }, glow);
    DrawLine3D((Vector3){ H, 4.02f, -H }, (Vector3){ H, 4.02f, H }, glow);

    // Crystal orbit rings
    Vector3 c = CrystalPos();
    DrawCircle3D(c, 1.5f, (Vector3){ 1, 0, 0.3f }, 80 + (float)GetTime() * 25, Fade((Color){ 255, 220, 120, 255 }, 0.7f));
    DrawCircle3D(c, 1.7f, (Vector3){ 0.3f, 0, 1 }, 70 - (float)GetTime() * 30, Fade((Color){ 0, 230, 255, 255 }, 0.5f));
}

// Soft additive glows (lamps, crystal, shard eyes, muzzle flash), hidden when behind walls
static void DrawGlowSprite(Camera3D cam, Vector3 p, float worldRadius, Color c, float alpha) {
    if (alpha <= 0.01f) return;
    Vector3 to = Vector3Subtract(p, cam.position);
    Vector3 fwd = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    float depth = Vector3DotProduct(to, fwd), dist = Vector3Length(to);
    if (depth < 0.3f) return;
    Ray ray = { cam.position, Vector3Scale(to, 1.0f / dist) };
    for (int i = 0; i < boxCount; i++) {
        RayCollision rc = GetRayCollisionBox(ray, BoxBounds(&boxes[i]));
        if (rc.hit && rc.distance < dist - worldRadius * 0.5f) return;
    }
    Vector2 sp = GetWorldToScreenEx(p, cam, ViewW(), ViewH());
    float r = worldRadius / (depth * tanf(cam.fovy * DEG2RAD * 0.5f)) * ViewH() * 0.5f;
    if (r < 2) return;
    DrawCircleGradient(sp, r, Fade(c, alpha), Fade(c, 0.0f));
}

static void DrawGlows(Camera3D cam) {
    BeginBlendMode(BLEND_ADDITIVE);
    for (int i = 0; i < 4; i++)
        DrawGlowSprite(cam, PILLAR_LAMPS[i], 2.2f, ToColor(LampColor(i), 1.0f), 0.55f * sky.lamps);
    DrawGlowSprite(cam, CrystalPos(), 2.6f, (Color){ 90, 220, 255, 255 }, 0.18f + 0.35f * sky.night);
    for (int i = 0; i < MAX_ENEMIES; i++) {
        if (!enemies[i].active) continue;
        Color c = enemies[i].runner ? (Color){ 255, 70, 120, 255 } : (Color){ 60, 240, 220, 255 };
        DrawGlowSprite(cam, enemies[i].pos, enemies[i].radius * 2.2f, c, 0.10f + 0.40f * sky.night);
    }
    EndBlendMode();
}

static float EnemyScale(const Enemy *e) { return e->spawnTime > 0 ? 1.0f - e->spawnTime / 0.6f : 1.0f; }

static void DrawEnemiesLit(void) {
    float time = (float)GetTime();
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &enemies[i];
        if (!e->active) continue;
        float r = e->radius * EnemyScale(e);
        Color body = e->runner ? (Color){ 230, 50, 90, 255 } : (Color){ 30, 200, 180, 255 };
        if (e->hitFlash > 0) body = EMISSIVE(WHITE);
        DrawSphereEx(e->pos, r * 0.75f, 8, 10, body);

        // Orbiting prism shards and the eye glow
        for (int k = 0; k < 3; k++) {
            float a = time * (e->runner ? 6 : 2.5f) + k * 2.094f;
            Vector3 sp = { e->pos.x + cosf(a) * r * 1.4f, e->pos.y + sinf(a * 1.3f) * 0.2f, e->pos.z + sinf(a) * r * 1.4f };
            DrawCubeV(sp, (Vector3){ 0.14f, 0.14f, 0.14f }, EMISSIVE(((Color){ 255, 220, 120, 255 })));
        }
        Vector3 toP = Vector3Normalize(Vector3Subtract(EyePos(), e->pos));
        DrawSphere(Vector3Add(e->pos, Vector3Scale(toP, r * 0.72f)), r * 0.22f, EMISSIVE(((Color){ 255, 250, 200, 255 })));
    }
}

static void DrawEnemiesGlow(void) {
    float shadowA = 0.25f + 0.35f * Clamp(sky.day, 0, 1);
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &enemies[i];
        if (!e->active) continue;
        float r = e->radius * EnemyScale(e);
        Color body = e->runner ? (Color){ 255, 70, 120, 255 } : (Color){ 60, 240, 220, 255 };
        DrawSphereWires(e->pos, r, 6, 8, Fade(body, 0.35f + 0.35f * sky.night));
        DrawCylinder((Vector3){ e->pos.x, 0.02f, e->pos.z }, r * 0.8f, r * 0.8f, 0.01f, 12, Fade(BLACK, shadowA));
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

static Vector3 GunMuzzleLocal(void) {
    Vector3 o = GunOrigin();
    return GV(o.x, o.y + 0.01f * GS, o.z + 0.47f * GS);
}

static void DrawGun3D(void) {
    Vector3 o = GunOrigin();
    Color body   = (Color){ 58, 64, 96, 255 };
    Color shroud = (Color){ 84, 94, 136, 255 };
    Color dark   = (Color){ 36, 40, 60, 255 };
    Color glow   = (Color){ 0, 230, 255, 255 };
    Color cell   = (Color){ 255, 150, 60, 255 };

    GunBox(o, 0, 0, 0,            0.11f, 0.11f, 0.38f, body);     // receiver
    DrawCubeWiresV(GV(o.x, o.y, o.z), (Vector3){ 0.112f * GS, 0.112f * GS, 0.382f * GS }, EMISSIVE(ColorLerp(body, glow, 0.35f)));
    GunBox(o, 0, 0.07f, 0.03f,    0.08f, 0.04f, 0.30f, shroud);   // top shroud
    Color glowE = EMISSIVE(glow);
    GunBox(o, -0.057f, 0.01f, 0.02f, 0.006f, 0.025f, 0.26f, glowE); // glow strips
    GunBox(o,  0.057f, 0.01f, 0.02f, 0.006f, 0.025f, 0.26f, glowE);
    GunBox(o, 0, 0.10f, -0.10f,   0.03f, 0.02f, 0.02f, glowE);     // rear sight
    GunBox(o, 0, 0.10f, 0.15f,    0.012f, 0.03f, 0.012f, glowE);   // front sight
    GunBox(o, 0, -0.11f, -0.08f,  0.07f, 0.14f, 0.08f, dark);     // grip
    GunBox(o, 0, -0.075f, 0.02f,  0.02f, 0.035f, 0.08f, dark);    // trigger guard
    GunBox(o, 0.064f, -0.01f, -0.08f, 0.03f, 0.06f, 0.10f, EMISSIVE(cell)); // energy cell

    GunTube(o, 0.19f, 0.40f, 0.030f, dark);                       // barrel
    for (int i = 0; i < 3; i++) {                                 // glowing coils
        float f = 0.24f + i * 0.05f;
        float pulse = 0.6f + 0.4f * sinf((float)GetTime() * 6 + i);
        GunTube(o, f - 0.008f, f + 0.008f, 0.042f, EMISSIVE(ColorLerp((Color){ 20, 70, 90, 255 }, glow, pulse)));
    }
    GunTube(o, 0.40f, 0.43f, 0.038f, shroud);                     // muzzle cap

    if (muzzleFlash > 0) {
        Vector3 m = GV(o.x, o.y + 0.01f * GS, o.z + 0.47f * GS);
        DrawSphere(m, 0.06f * GS, EMISSIVE(((Color){ 255, 210, 110, 255 })));
        DrawSphere(m, 0.035f * GS, EMISSIVE(WHITE));
    }
}

// Small clock showing the time of day with a sun or moon
static void DrawClock(int x, int y) {
    Color panel = (Color){ 12, 14, 28, 200 };
    DrawRectangleRounded((Rectangle){ (float)x, (float)y, 150, 34 }, 0.5f, 8, panel);
    int hours = (int)(dayTime * 24.0f) % 24, mins = ((int)(dayTime * 24.0f * 60.0f) % 60) / 10 * 10;
    bool night = sky.night > 0.5f;
    Vector2 ic = { x + 20.0f, y + 17.0f };
    if (!night) {
        Color sun = (Color){ 255, 205, 90, 255 };
        for (int k = 0; k < 8; k++) {
            float a = k * PI / 4 + (float)GetTime() * 0.5f;
            DrawLineEx((Vector2){ ic.x + cosf(a) * 9, ic.y + sinf(a) * 9 }, (Vector2){ ic.x + cosf(a) * 13, ic.y + sinf(a) * 13 }, 2, sun);
        }
        DrawCircleV(ic, 7, sun);
    } else {
        DrawCircleV(ic, 10, (Color){ 225, 232, 255, 255 });
        DrawCircleV((Vector2){ ic.x + 5, ic.y - 4 }, 9, (Color){ 12, 14, 28, 255 });
    }
    const char *label = sky.twilight > 0.5f ? (dayTime < 0.5f ? "DAWN" : "DUSK") : (night ? "NIGHT" : "DAY");
    DrawText(TextFormat("%02d:%02d", hours, mins), x + 40, y + 8, 20, WHITE);
    DrawText(label, x + 104, y + 10, 16, night ? (Color){ 170, 180, 255, 255 } : (Color){ 255, 220, 120, 255 });
}

static void DrawVignette(void) {
    int w = ViewW(), h = ViewH();
    Color edge = Fade(BLACK, 0.35f);
    DrawRectangleGradientV(0, 0, w, h / 6, edge, BLANK);
    DrawRectangleGradientV(0, h - h / 6, w, h / 6, BLANK, edge);
    DrawRectangleGradientH(0, 0, w / 8, h, edge, BLANK);
    DrawRectangleGradientH(w - w / 8, 0, w / 8, h, BLANK, edge);
}

static void DrawHUD(void) {
    int w = ViewW(), h = ViewH();
    if (dev.mobile) DrawClock(w - 250, 18); else DrawClock(w - 170, 40);
    if (skyBannerTime > 0) {
        const char *t = skyBanner;
        int tw = MeasureText(t, 28);
        Color c = sky.night > 0.5f ? (Color){ 170, 180, 255, 255 } : (Color){ 255, 200, 120, 255 };
        float fade = Clamp(skyBannerTime, 0, 1);
        DrawRectangleRounded((Rectangle){ w / 2.0f - tw / 2.0f - 18, h / 2.0f + 90, tw + 36.0f, 44 }, 0.5f, 8, Fade(BLACK, 0.55f * fade));
        DrawText(t, w / 2 - tw / 2, h / 2 + 98, 28, Fade(c, fade));
    }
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

// ---------------------------------------------------------------------------
// Settings and best score, saved in a small text file next to the game
// ---------------------------------------------------------------------------
static int setSens = 5;          // look speed 1..10
static int setVolume = 8;        // sound 0..10
static bool setShowFps = true;   // (time-of-day setting lives with the sky code)
static int bestScore = 0, bestWave = 0;

static float baseLookSens;

static const char *SavePath(void) { return TextFormat("%sprism-warden-save.txt", GetApplicationDirectory()); }

static void ApplySettings(void) {
    dev.lookSens = baseLookSens * setSens / 5.0f;
    if (audioOk) SetMasterVolume(setVolume / 10.0f);
}

static void SaveGameData(void) {
    char buf[256];
    snprintf(buf, sizeof(buf), "best_score %d\nbest_wave %d\nlook_speed %d\nvolume %d\nshow_fps %d\ntime_mode %d\n",
             bestScore, bestWave, setSens, setVolume, setShowFps ? 1 : 0, setTimeMode);
    SaveFileText(SavePath(), buf);
}

static int ReadKey(const char *text, const char *key, int fallback) {
    const char *at = strstr(text, key);
    int v;
    if (at && sscanf(at + strlen(key), " %d", &v) == 1) return v;
    return fallback;
}

static void LoadGameData(void) {
    const char *path = SavePath();
    if (!FileExists(path)) return;
    char *text = LoadFileText(path);
    if (!text) return;
    bestScore  = ReadKey(text, "best_score", 0);
    bestWave   = ReadKey(text, "best_wave", 0);
    setSens    = (int)Clamp((float)ReadKey(text, "look_speed", setSens), 1, 10);
    setVolume  = (int)Clamp((float)ReadKey(text, "volume", setVolume), 0, 10);
    setShowFps = ReadKey(text, "show_fps", setShowFps ? 1 : 0) != 0;
    setTimeMode = (int)Clamp((float)ReadKey(text, "time_mode", setTimeMode), 0, 2);
    UnloadFileText(text);
}

// ---------------------------------------------------------------------------
// Buttons shared by the home screen, pause menu and game-over screen.
// Mouse, keyboard (arrows / W S / Enter) and touch all work.
// ---------------------------------------------------------------------------
#if defined(PLATFORM_WEB)
#define CAN_QUIT 0
#else
#define CAN_QUIT 1
#endif

static int touchCountNow = 0, touchCountBefore = 0;   // updated once per frame
static bool tapThisFrame = false;                     // browser: a tap or click happened since last frame
static Vector2 tapPos = { 0, 0 };

#if defined(PLATFORM_WEB)
// In a browser a quick tap can begin and end between two frames, so the page itself
// counts every press (finger or mouse) and remembers where it was.
EM_JS(void, InstallTapListener, (void), {
    Module.tapCount = 0; Module.tapX = 0; Module.tapY = 0;
    var c = Module.canvas;
    c.addEventListener('pointerdown', function (e) {
        var r = c.getBoundingClientRect();
        Module.tapX = (e.clientX - r.left) * c.width / r.width;
        Module.tapY = (e.clientY - r.top) * c.height / r.height;
        Module.tapCount++;
    }, { capture: true, passive: true });
});
EM_JS(int, TapCount, (void), { return Module.tapCount | 0; });
EM_JS(float, TapX, (void), { return Module.tapX; });
EM_JS(float, TapY, (void), { return Module.tapY; });
#endif

static void UpdatePointer(void) {
    touchCountBefore = touchCountNow;
    touchCountNow = GetTouchPointCount();
#if defined(PLATFORM_WEB)
    static int lastTaps = 0;
    int taps = TapCount();
    tapThisFrame = taps != lastTaps;
    lastTaps = taps;
    if (tapThisFrame) tapPos = (Vector2){ TapX(), TapY() };
#endif
}

static Vector2 PointerPos(void) {
    if (tapThisFrame) return tapPos;
    return touchCountNow > 0 ? GetTouchPosition(0) : GetMousePosition();
}
static bool PointerPressed(void) {
    return tapThisFrame || IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || (touchCountNow > 0 && touchCountBefore == 0);
}

static int menuSelected = 0;
static Vector2 lastPointer = { -1, -1 };

static Rectangle MenuRect(int i, float top, float w) {
    return (Rectangle){ ViewW() / 2.0f - w / 2, top + i * 64.0f, w, 52 };
}

// Returns the button chosen this frame, or -1. For settings rows, *side says
// whether to go down (-1: left arrow / left part clicked) or up (+1).
static int UpdateMenu(int count, float top, float w, int *side) {
    if (menuSelected >= count) menuSelected = 0;
    Vector2 m = ToView(PointerPos());
    bool moved = Vector2Distance(m, lastPointer) > 0.5f;
    lastPointer = m;
    for (int i = 0; i < count; i++) {
        Rectangle r = MenuRect(i, top, w);
        if (!CheckCollisionPointRec(m, r)) continue;
        if (moved) menuSelected = i;
        if (PointerPressed()) {
            menuSelected = i;
            if (side) *side = (m.x < r.x + r.width * 0.3f) ? -1 : 1;
            return i;
        }
    }
    if (IsKeyPressed(KEY_DOWN) || IsKeyPressed(KEY_S)) menuSelected = (menuSelected + 1) % count;
    if (IsKeyPressed(KEY_UP) || IsKeyPressed(KEY_W)) menuSelected = (menuSelected + count - 1) % count;
    if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE)) { if (side) *side = 1; return menuSelected; }
    if (side && (IsKeyPressed(KEY_LEFT) || IsKeyPressed(KEY_A)))  { *side = -1; return menuSelected; }
    if (side && (IsKeyPressed(KEY_RIGHT) || IsKeyPressed(KEY_D))) { *side = 1;  return menuSelected; }
    return -1;
}

static void DrawMenu(const char **items, int count, float top, float w) {
    for (int i = 0; i < count; i++) {
        Rectangle r = MenuRect(i, top, w);
        bool sel = (i == menuSelected);
        if (sel) DrawRectangleRounded((Rectangle){ r.x - 4, r.y - 4, r.width + 8, r.height + 8 }, 0.35f, 8, Fade((Color){ 0, 230, 255, 255 }, 0.25f));
        DrawRectangleRounded(r, 0.3f, 8, sel ? (Color){ 0, 180, 210, 255 } : Fade((Color){ 40, 46, 70, 255 }, 0.92f));
        DrawRectangleRoundedLines(r, 0.3f, 8, (Color){ 120, 220, 255, 255 });
        int tw = MeasureText(items[i], 28);
        DrawText(items[i], (int)(r.x + r.width / 2 - tw / 2), (int)(r.y + 12), 28, sel ? BLACK : WHITE);
    }
}

static void GoToMenu(void) { menuSelected = 0; lastPointer = ToView(PointerPos()); }

// ---------------------------------------------------------------------------
// Home screen
// ---------------------------------------------------------------------------
typedef enum { HOME_MAIN, HOME_HELP, HOME_SETTINGS } HomePage;
static HomePage homePage = HOME_MAIN;

static const char *homeItems[] = { "PLAY", "HOW TO PLAY", "SETTINGS", "QUIT" };
#if defined(PLATFORM_WEB)
#define HOME_ITEMS 3          // no QUIT button in a browser
#else
#define HOME_ITEMS 4
#endif
static float HomeMenuTop(void) { return ViewH() / 2.0f - 40; }

static void DrawGlowTitle(const char *t, int y, int size) {
    float pulse = 0.5f + 0.5f * sinf((float)GetTime() * 2.0f);
    int x = ViewW() / 2 - MeasureText(t, size) / 2;
    for (int i = 3; i >= 1; i--)
        DrawText(t, x, y + i * 2, size, Fade((Color){ 255, 60, 140, 255 }, 0.18f));
    DrawText(t, x - 2, y, size, Fade((Color){ 255, 220, 120, 255 }, 0.35f + 0.25f * pulse));
    DrawText(t, x, y - 2, size, (Color){ 0, 230, 255, 255 });
}

static void DrawHome(void) {
    int w = ViewW(), h = ViewH();
    DrawRectangleGradientV(0, 0, w, h, Fade(BLACK, 0.25f), Fade((Color){ 10, 5, 30, 255 }, 0.8f));

    int titleY = (int)(h * 0.10f);
    DrawGlowTitle("PRISM WARDEN", titleY, 84);
    DrawCenteredText("Hold the arena against the shard waves", titleY + 96, 24, (Color){ 220, 220, 255, 255 });
    int lineW = 420;
    DrawRectangle(w / 2 - lineW / 2, titleY + 132, lineW, 2, Fade((Color){ 0, 230, 255, 255 }, 0.6f));

    float top = HomeMenuTop();
    if (homePage == HOME_MAIN) {
        DrawMenu(homeItems, HOME_ITEMS, top, 340);
    } else if (homePage == HOME_HELP) {
        Rectangle panel = { w / 2.0f - 380, top - 50, 760, 270 };
        DrawRectangleRounded(panel, 0.08f, 8, Fade((Color){ 15, 18, 35, 255 }, 0.92f));
        DrawRectangleRoundedLines(panel, 0.08f, 8, (Color){ 120, 220, 255, 255 });
        int x = (int)panel.x + 30, y = (int)panel.y + 22;
        DrawText("GOAL", x, y, 22, (Color){ 0, 230, 255, 255 });
        DrawText("Survive the waves. Clearing a wave heals you +20.", x + 120, y, 22, WHITE); y += 36;
        DrawCircle(x + 10, y + 10, 9, (Color){ 30, 200, 180, 255 });
        DrawText("Teal shard: slow, takes a few hits. 100 points.", x + 30, y, 22, WHITE); y += 32;
        DrawCircle(x + 10, y + 10, 7, (Color){ 230, 50, 90, 255 });
        DrawText("Red shard (wave 2+): fast, one hit. 150 points.", x + 30, y, 22, WHITE); y += 44;
        DrawText("CONTROLS", x, y, 22, (Color){ 0, 230, 255, 255 }); y += 32;
        if (dev.mobile) {
            DrawText("Left thumb: move      Right thumb: look", x, y, 22, WHITE); y += 30;
            DrawText("FIRE: shoot (slide to aim)      JUMP: jump", x, y, 22, WHITE); y += 30;
            DrawText("Pause button: top right", x, y, 22, WHITE);
        } else {
            DrawText("Mouse: look      W A S D: move      Space: jump", x, y, 22, WHITE); y += 30;
            DrawText("Left click: shoot (hold for rapid fire)", x, y, 22, WHITE); y += 30;
            DrawText("Esc: pause menu", x, y, 22, WHITE);
        }
        const char *back[] = { "BACK" };
        menuSelected = 0;
        DrawMenu(back, 1, panel.y + panel.height + 16, 240);
    } else {
        static char row0[48], row1[48], row2[48], row3[48];
        snprintf(row0, sizeof(row0), "LOOK SPEED   <  %d  >", setSens);
        snprintf(row1, sizeof(row1), "SOUND   <  %d  >", setVolume);
        snprintf(row2, sizeof(row2), "SHOW FPS   <  %s  >", setShowFps ? "ON" : "OFF");
        snprintf(row3, sizeof(row3), "TIME OF DAY   <  %s  >", timeModeNames[setTimeMode]);
        const char *items[] = { row0, row1, row2, row3, "BACK" };
        DrawMenu(items, 5, top - 50, 440);
        DrawCenteredText(dev.mobile ? "Tap the left or right side of a setting to change it"
                                    : "Click left/right side, or use the arrow keys",
                         (int)top - 50 + 5 * 64 + 6, 18, (Color){ 180, 200, 220, 255 });
    }

    // Footer: best score and detected device
    if (bestScore > 0)
        DrawCenteredText(TextFormat("BEST SCORE %d   -   BEST WAVE %d", bestScore, bestWave), h - 92, 24, (Color){ 255, 220, 120, 255 });
    DrawCenteredText(TextFormat("Device detected: %s", dev.name), h - 58, 20, (Color){ 120, 255, 180, 255 });
    DrawCenteredText(TextFormat("Settings: %s", dev.settings), h - 32, 16, (Color){ 160, 180, 200, 255 });
}

// Returns true when the player asked to quit the game
static bool UpdateHome(bool *startGame) {
    bool back = IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACK);
    float top = HomeMenuTop();
    if (homePage == HOME_MAIN) {
        if (back && CAN_QUIT) return true;
        int c = UpdateMenu(HOME_ITEMS, top, 340, NULL);
        if (c == 0) *startGame = true;
        else if (c == 1) { homePage = HOME_HELP; GoToMenu(); }
        else if (c == 2) { homePage = HOME_SETTINGS; GoToMenu(); }
        else if (c == 3 && CAN_QUIT) return true;
    } else if (homePage == HOME_HELP) {
        int c = UpdateMenu(1, top - 50 + 270 + 16, 240, NULL);   // matches the BACK button in DrawHome
        if (c == 0 || back) { homePage = HOME_MAIN; GoToMenu(); menuSelected = 1; }
    } else {
        int side = 1;
        int c = UpdateMenu(5, top - 50, 440, &side);
        if (c == 0) setSens = (int)Clamp((float)(setSens + side), 1, 10);
        if (c == 1) setVolume = (int)Clamp((float)(setVolume + side), 0, 10);
        if (c == 2) setShowFps = !setShowFps;
        if (c == 3) { setTimeMode = (setTimeMode + (side > 0 ? 1 : 2)) % 3; if (setTimeMode == 0) dayTime = 0.30f; }
        if (c >= 0 && c <= 3) { ApplySettings(); SaveGameData(); if (c == 1) Play(sndHit); }
        if (c == 4 || back) { homePage = HOME_MAIN; GoToMenu(); menuSelected = 2; }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Pause menu and game-over screen
// ---------------------------------------------------------------------------
static const char *pauseItems[] = { "RESUME", "RESTART", "HOME SCREEN", "QUIT GAME" };
#if defined(PLATFORM_WEB)
#define PAUSE_ITEMS 3         // no QUIT GAME button in a browser
#else
#define PAUSE_ITEMS 4
#endif
static float PauseTop(void) { return ViewH() / 2.0f - 60; }

static void DrawPauseMenu(void) {
    DrawRectangle(0, 0, ViewW(), ViewH(), Fade((Color){ 5, 5, 20, 255 }, 0.7f));
    DrawCenteredText("PAUSED", (int)PauseTop() - 110, 70, (Color){ 0, 230, 255, 255 });
    DrawMenu(pauseItems, PAUSE_ITEMS, PauseTop(), 340);
    if (!dev.mobile) DrawCenteredText("ESC resume   R restart   H home   Q quit", (int)PauseTop() + 4 * 64 + 10, 20, (Color){ 200, 200, 230, 255 });
}

static int UpdatePauseMenu(void) {
    int c = UpdateMenu(PAUSE_ITEMS, PauseTop(), 340, NULL);
    if (c >= 0) return c;
    if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACK)) return 0;
    if (IsKeyPressed(KEY_R)) return 1;
    if (IsKeyPressed(KEY_H)) return 2;
    if (IsKeyPressed(KEY_Q) && CAN_QUIT) return 3;
    return -1;
}

static const char *overItems[] = { "PLAY AGAIN", "HOME SCREEN" };
static float OverTop(void) { return ViewH() / 2.0f + 40; }

static void DrawGameOver(void) {
    DrawRectangle(0, 0, ViewW(), ViewH(), Fade((Color){ 40, 0, 10, 255 }, 0.7f));
    int y = (int)OverTop() - 210;
    DrawCenteredText("THE ARENA FELL", y, 70, (Color){ 255, 80, 100, 255 });
    DrawCenteredText(TextFormat("Score %d     Wave %d     Shards destroyed %d", score, wave, kills), y + 95, 28, WHITE);
    if (newBest) DrawCenteredText("NEW BEST SCORE!", y + 140, 30, (Color){ 255, 220, 120, 255 });
    else if (bestScore > 0) DrawCenteredText(TextFormat("Best: %d", bestScore), y + 140, 24, (Color){ 200, 200, 230, 255 });
    if (gameOverTime > 0.8f) {
        DrawMenu(overItems, 2, OverTop(), 340);
        if (!dev.mobile) DrawCenteredText("R play again   ESC home screen", (int)OverTop() + 2 * 64 + 10, 20, (Color){ 200, 200, 230, 255 });
    }
}

static int UpdateGameOver(void) {
    if (gameOverTime <= 0.8f) return -1;   // short delay so a held button doesn't skip this screen
    int c = UpdateMenu(2, OverTop(), 340, NULL);
    if (c >= 0) return c;
    if (IsKeyPressed(KEY_R)) return 0;
    if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_H) || IsKeyPressed(KEY_BACK)) return 1;
    return -1;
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
    autoTest = shotFile != NULL;

    unsigned int flags = FLAG_VSYNC_HINT;
    if (dev.msaa) flags |= FLAG_MSAA_4X_HINT;
    if (!dev.mobile) flags |= FLAG_WINDOW_RESIZABLE;
#if defined(PLATFORM_WEB)
    flags |= FLAG_WINDOW_RESIZABLE;                          // follow the browser size and phone rotation
#endif
    SetConfigFlags(flags);
#if defined(PLATFORM_WEB)
    InstallTapListener();
#endif
#if defined(PLATFORM_ANDROID)
    InitWindow(0, 0, "Prism Warden");                        // full screen on phones
#elif defined(PLATFORM_WEB)
    InitWindow(EM_ASM_INT({ return window.innerWidth; }), EM_ASM_INT({ return window.innerHeight; }), "Prism Warden");
#else
    if (dev.mobile) InitWindow(1170, 540, "Prism Warden (mobile mode)");   // phone-shaped preview
    else InitWindow(SCREEN_W, SCREEN_H, "Prism Warden");
#endif
#if !defined(PLATFORM_WEB)
    SetTargetFPS(dev.targetFps);                             // (a browser paces frames itself)
#endif

    InitAudioDevice();
    audioOk = IsAudioDeviceReady();
    if (audioOk) {
        sndShot = MakeSound(0.12f, SynShot);
        sndHit  = MakeSound(0.08f, SynHit);
        sndKill = MakeSound(0.30f, SynKill);
        sndHurt = MakeSound(0.20f, SynHurt);
        SetSoundVolume(sndShot, 0.5f);
    }

    baseLookSens = dev.lookSens;
    setShowFps = !dev.mobile;
    LoadGameData();
    ApplySettings();

    LoadGraphics();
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

    // "--shot file.png --home help" captures a home screen page instead (main, help or settings)
    bool shotHome = false;
    for (int i = 1; i < argc; i++) if (strcmp(argv[i], "--home") == 0) {
        shotHome = true;
        if (i + 1 < argc && strcmp(argv[i + 1], "help") == 0) homePage = HOME_HELP;
        if (i + 1 < argc && strcmp(argv[i + 1], "settings") == 0) homePage = HOME_SETTINGS;
    }
    if (shotFile && !shotHome) { ResetGame(); state = STATE_PLAY; }
    // "--time 0.8" sets the time of day for the screenshot (0 = midnight, 0.5 = noon)
    for (int i = 1; i + 1 < argc; i++) if (strcmp(argv[i], "--time") == 0) {
        setTimeMode = 0;
        dayTime = (float)atof(argv[i + 1]);
        UpdateSky();
        wasNight = sky.night > 0.5f;
    }

    while (!quit && !WindowShouldClose()) {   // WindowShouldClose = window close button
        float dt = GetFrameTime();
        if (dt > 0.05f) dt = 0.05f;
        UpdatePointer();

        // The game is played sideways: ask phone players to rotate
        if (dev.mobile && GetScreenHeight() > GetScreenWidth()) {
            if (state == STATE_PLAY) { state = STATE_PAUSED; GoToMenu(); }
            BeginDrawing();
            ClearBackground((Color){ 10, 10, 22, 255 });
            int w = GetScreenWidth(), h = GetScreenHeight();
            Rectangle phone = { w / 2.0f - 30, h / 2.0f - 120, 60, 100 };
            float tilt = sinf((float)GetTime() * 2.0f) * 0.5f + 0.5f;
            DrawRectanglePro((Rectangle){ w / 2.0f, h / 2.0f - 70, phone.width, phone.height },
                             (Vector2){ phone.width / 2, phone.height / 2 }, -90.0f * tilt, (Color){ 0, 230, 255, 255 });
            const char *t1 = "Turn your phone sideways";
            DrawText(t1, w / 2 - MeasureText(t1, 22) / 2, h / 2 + 10, 22, WHITE);
            const char *t2 = "Prism Warden plays in landscape";
            DrawText(t2, w / 2 - MeasureText(t2, 16) / 2, h / 2 + 44, 16, (Color){ 180, 200, 220, 255 });
            EndDrawing();
            continue;
        }
        if (shotFile) {
            dt = 1.0f / 60.0f;
            frameNo++;
            if (frameNo == 175 && state == STATE_PLAY) Shoot();
            if (frameNo == 178) { TakeScreenshot(shotFile); quit = true; }
        }

        if (state == STATE_HOME) {
            bool startGame = false;
            if (UpdateHome(&startGame) && CAN_QUIT) quit = true;
            if (startGame) {
                ResetGame();
                ResetTouches();
                state = STATE_PLAY;
                CaptureMouse();
                fireTimer = 0.3f;              // don't fire from the click on PLAY
            }
        } else if (state == STATE_PLAY) {
            if (dev.mobile) UpdateTouchControls();
            // Esc, the pause button, phone Back, or switching away opens the pause menu
            if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACK) || touchPausePressed || (!IsWindowFocused() && !shotFile)) {
                state = STATE_PAUSED;
                GoToMenu();
                ReleaseMouse();
            }

            if (state == STATE_PLAY) {
            if (!autoTest) UpdatePlayer(dt);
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
            } else if (choice == 2) {          // home screen
                ResetGame();
                state = STATE_HOME;
                homePage = HOME_MAIN;
                GoToMenu();
            } else if (choice == 3 && CAN_QUIT) {
                quit = true;
            }
        } else if (state == STATE_GAMEOVER) {
            if (gameOverTime == 0) {           // first frame of game over: record best score
                newBest = score > bestScore;
                if (newBest) bestScore = score;
                if (wave > bestWave) bestWave = wave;
                SaveGameData();
                GoToMenu();
            }
            gameOverTime += dt;
            int choice = UpdateGameOver();
            if (choice == 0) {
                ResetGame();
                ResetTouches();
                state = STATE_PLAY;
                CaptureMouse();
                fireTimer = 0.3f;
            } else if (choice == 1) {
                ResetGame();
                state = STATE_HOME;
                homePage = HOME_MAIN;
                GoToMenu();
            }
        }

        // Effects keep animating (frozen while paused)
        if (state == STATE_PAUSED) dt = 0;

        // Day / night: a full day takes 5 minutes in game; the home screen runs it faster for show
        if (state == STATE_PLAY) AdvanceTime(dt, DAY_LENGTH);
        else if (state == STATE_HOME) AdvanceTime(dt, 60.0f);
        UpdateSky();
        if (state == STATE_PLAY) {
            bool isNight = sky.night > 0.5f;
            if (isNight != wasNight) {
                skyBanner = isNight ? "NIGHT FALLS - THE SHARDS GROW BOLDER" : "DAWN BREAKS";
                skyBannerTime = 3.0f;
            }
            wasNight = isNight;
        }
        skyBannerTime -= dt;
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
        if (state == STATE_HOME) {             // slow cinematic orbit behind the home screen
            float t = (float)GetTime() * 0.12f;
            cam.position = (Vector3){ sinf(t) * 15.0f, 7.0f + sinf(t * 2.3f) * 1.0f, cosf(t) * 15.0f };
            cam.target = (Vector3){ 0, 1.0f, 0 };
        }

        // 2. Draw. The gun goes into its own layer first so it never pokes into walls.
        EnsureLayers();
        bool showGun = (state == STATE_PLAY || state == STATE_PAUSED);
        if (showGun) {
            BeginTextureMode(gunLayer);
            ClearBackground(BLANK);
            BeginMode3D(gunCam);
                BeginLitGun(GunMuzzleLocal());
                DrawGun3D();
                EndLit();
            EndMode3D();
            EndTextureMode();
        }

        if (useCanvas) BeginTextureMode(canvas); else BeginDrawing();
        ClearBackground((Color){ 10, 10, 22, 255 });
        DrawSky(cam, ViewW(), ViewH());
        BuildWorldLights(state == STATE_PLAY || state == STATE_PAUSED);
        BeginMode3D(cam);
            BeginLit(cam);
                DrawWorldLit();
                DrawEnemiesLit();
            EndLit();
            DrawWorldGlow();
            DrawEnemiesGlow();
            DrawEffects();
        EndMode3D();
        DrawGlows(cam);
        if (showGun)
            DrawTextureRec(gunLayer.texture, (Rectangle){ 0, 0, (float)gunLayer.texture.width, -(float)gunLayer.texture.height },
                           (Vector2){ 0, 0 }, WHITE);
        DrawVignette();

        if (state == STATE_PLAY) {
            DrawHUD();
            if (dev.mobile) DrawTouchControls();
        } else if (state == STATE_PAUSED) {
            DrawHUD();
            DrawPauseMenu();
        } else if (state == STATE_HOME) {
            DrawHome();
        } else {
            DrawGameOver();
        }
        if (setShowFps) { if (dev.mobile) DrawFPS(18, 104); else DrawFPS(ViewW() - 90, 10); }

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
    UnloadGraphics();
    CloseWindow();
    return 0;
}
