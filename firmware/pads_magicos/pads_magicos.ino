// ============================================================
//  PADS MÁGICOS — placa Cerebro v6 (sintetizador de madera)
//  Para tocar suave y acompañar al sintetizador ambiental de la Placa 1.
//  Cinco pads, cada uno con un mecanismo de síntesis DISTINTO (no variaciones
//  de la misma receta), todos con modulaciones lentas propias:
//
//    AURORA   aditiva: 8 armónicos naturales. Una «ola de luz» recorre los
//             armónicos de abajo hacia arriba y vuelve, y cada armónico titila a
//             su ritmo. Impares a la izquierda, pares a la derecha.
//    ETER     coro de senos: cuatro senos casi al unísono + octavas que respiran.
//             El batido entre ellos gira lento en el estéreo. Profundo y quieto.
//    MAREA    seno plegado (wavefolder): el pliegue sube y baja como una ola,
//             así los armónicos florecen y se retiran; un sesgo lento cambia el color.
//    POLVO    granular: un colchón suave y, encima, granos de luz que nacen en la
//             octava, la quinta o dos octavas arriba, cada uno en otro lugar del estéreo.
//    ESPIRAL  sierra tibia por un phaser de 6 etapas que gira lento, con la
//             izquierda y la derecha desfasadas: el sonido da vueltas.
//
//  Cada nota guarda el pad con que nació: si cambias de pad con notas sonando,
//  esas siguen igual y las nuevas salen con el pad nuevo (se pueden superponer).
//  Todas las voces derivan ±3 cents como un sintetizador analógico.
//
//  Efectos: ensemble estéreo, reverb larga (8 líneas moduladas, hasta 15 s) con
//  SHIMMER (la cola sube una octava o una quinta, filtrada para que no chille) y
//  CONGELAR (la cola queda sonando para siempre). RESPIRO: una ola de ~40 s que
//  mueve la luz y la reverb de todo, para que el sonido nunca quede quieto.
//
//  ESCALA MI (encendida al partir): cada tecla cae en Mi mayor hexatónica
//  (Mi Fa# Sol# La Si Do#), la misma del sintetizador ambiental, así nada choca.
//  ACORDE: cada tecla toca sola, con su quinta (1-5) o abierta (1-5-9).
//
//  Controles de la Cerebro:
//    B1 = siguiente pad        B2 = congelar la reverb
//    encoder = transponer (±12)            pulsador del encoder = sostenido
//
//  Placa Control, de izquierda a derecha:
//    P1 LUZ   P2 MOVIMIENTO   P3 ATAQUE   P4 COLA   P5 ANCHO   P6 SHIMMER   P7 ESPACIO   P8 VOLUMEN
//    S1–S5  AURORA · ETER · MAREA · POLVO · ESPIRAL
//    S6  sub-octava sí/no (solo en las notas graves)
//    S7  acorde: sola → 1-5 → 1-5-9      S8  escala Mi sí/no
//    S9  sostenido     S10 octava −     S11 octava +     S12 congelar
//    S13 respiro sí/no S14 transposición a 0
//    S15 shimmer en octava ↔ quinta      S16 pánico (silencio)
//
//  Compilar con «USB CDC On Boot: Enabled». El audio corre en el núcleo 0 y
//  el teclado, los controles y la OLED en el loop (núcleo 1).
// ============================================================
#pragma GCC optimize("O2")
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ESP_I2S.h>
#include <math.h>

// ---- Pines (placa Cerebro en KiCad) ----
#define PIN_SDA   8
#define PIN_SCL   9
#define ENC_A     40
#define ENC_B     39
#define ENC_SW    38
#define BTN_1     44
#define BTN_2     45
#define I2S_BCK   5
#define I2S_LCK   6
#define I2S_DIN   7

// ---- Placa Control (multiplexores CD74HC4051) ----
#define PIN_POT   4
#define PIN_BT1   14
#define PIN_BT2   18
const uint8_t SEL_MUX[3] = {15, 16, 17};
const uint8_t COL_CH[8]  = {3, 0, 1, 2, 4, 6, 7, 5};
#define POTS_SOLDADOS 1          // 0 = usa los valores por defecto de abajo

// 1 = cable 1 del teclado soldado en B6 y el 15 en A0 (la placa de Gonzalo)
#define TECLADO_INVERTIDO 1

// ---- Audio ----
#define SR        32000
#define BLOQUE    64
#define NVOCES    12
#define NOTA_BASE_HZ 130.81f    // Do3 en la tecla más grave
#define N_TECLAS  49
#define TOPE_HZ   6000.0f       // ningún armónico sobre esto: nada chillón
#define DERIVA_CENTS 3.0f
#define GAN_VOZ   0.22f
#define MAX_GRANOS 6
#define UMBRAL_LIM 0.6f
#define VOLUMEN    0.8f         // el PCM5102 entrega 2,1 Vrms a escala completa: satura amplis chicos
#define TONO_HZ    6000.0f
#define GRAVES     0.5f         // +3,5 dB bajo ~180 Hz
const float DT_BLOQUE = (float)BLOQUE / SR;

// ============================================================
//  PADS
// ============================================================
enum { AURORA, ETER, MAREA, POLVO, ESPIRAL };
struct Pad { const char *nombre; const char *lema; float ganancia; };
const Pad PADS[] = {
  {"AURORA",  "luz en armonicos", 1.00f},
  {"ETER",    "coro de senos",    0.95f},
  {"MAREA",   "seno plegado",     1.00f},
  {"POLVO",   "granos de luz",    1.10f},
  {"ESPIRAL", "fase que gira",    1.00f},
};
const int N_PADS = sizeof(PADS) / sizeof(PADS[0]);

// ---- lo que mueven los controles (lo lee la tarea de audio) ----
volatile float luz = 0.45f, movimiento = 0.4f, ataqueSeg = 0.8f, colaSeg = 4.0f;
volatile float ancho = 0.6f, shimmer = 0.3f, espacio = 0.6f, volumen = 0.8f;
volatile bool  subOn = true, escalaMi = true, congelar = false, respiro = true, shimmerQuinta = false;
volatile int   modoAcorde = 0;               // 0 sola, 1 quinta, 2 abierto
volatile bool  sostenido = false, panico = false;
volatile int   octava = 0, transp = 0;
volatile int   padPedido = 0;
volatile int   vocesSonando = 0;
volatile float cargaCPU = 0;
const char *NOMBRE_ACORDE[3] = {"SOLA", "1-5", "1-5-9"};

float luzEf = 0.45f, movEf = 0.4f;           // con el respiro aplicado (solo el audio)
float cAtk = 0, cRel = 0;
float limEnv = 0, limGan = 1, limMinBloque = 1, tonoL = 0, tonoR = 0, bajoL = 0, bajoR = 0;
volatile float limMin = 1;

// ============================================================
//  TABLA DE SENO Y AZAR
// ============================================================
#define TAB_BITS 11
#define TAB (1 << TAB_BITS)
float SENO[TAB + 1];
const float FASE_POR_HZ = 4294967296.0f / SR;

static inline float tabla(uint32_t ph) {
  uint32_t i = ph >> (32 - TAB_BITS);
  float f = (ph & ((1u << (32 - TAB_BITS)) - 1)) * (1.0f / (1u << (32 - TAB_BITS)));
  return SENO[i] + f * (SENO[i + 1] - SENO[i]);
}
static inline float seno(float fase) {             // fase en ciclos, cualquier valor
  int e = (int)fase; if (fase < 0) e--;
  fase -= e;
  float x = fase * TAB; int i = (int)x; if (i >= TAB) i = TAB - 1;
  float f = x - i;
  return SENO[i] + f * (SENO[i + 1] - SENO[i]);
}
static inline uint32_t incDe(float hz) { return (uint32_t)(hz * FASE_POR_HZ); }

static uint32_t semilla = 0x2545F491u;
static inline uint32_t azarU() { semilla ^= semilla << 13; semilla ^= semilla >> 17; semilla ^= semilla << 5; return semilla; }
static inline float azar() { return (azarU() >> 8) * (1.0f / 16777216.0f); }

static inline float blep(float t, float dt, float inv) {
  if (t < dt) { t *= inv; return t + t - t * t - 1.0f; }
  if (t > 1.0f - dt) { t = (t - 1.0f) * inv; return t * t + t + t + 1.0f; }
  return 0.0f;
}
static inline float sierra(float ph, float dt, float inv) { return 2.0f * ph - 1.0f - blep(ph, dt, inv); }
static inline float coefAllpass(float f) { float t = tanf(PI * f / SR); return (t - 1.0f) / (t + 1.0f); }

// ============================================================
//  VOCES
// ============================================================
struct Grano { uint32_t ph, inc; float t, dt, gl, gr; };
struct Voz {
  bool activa, pendiente; uint8_t pad, et; int16_t nota; uint32_t orden;
  float f, env, nivel, edad, kt;
  float deriva, derivaObj; int derivaCuenta;
  float lfo[3], rc[8];
  uint8_t nh; uint32_t ph[8], inc[8]; float gIzq[8], gDer[8];   // banco de senos
  uint32_t phSub;
  float z[8];                                                   // MAREA: filtros
  float fs1, fs2, lp1, lp2, apL[6], apR[6], ultL, ultR;         // ESPIRAL
  Grano granos[MAX_GRANOS]; float espera;                       // POLVO
};
Voz voces[NVOCES];
// prototipos a mano (si no, el IDE los pone antes de la struct y no compila)
void renderVoz(Voz &v, float *__restrict L, float *__restrict R);
void renderBanco(Voz &v, float *__restrict L, float *__restrict R);
void bloqueAurora(Voz &v, float fd);
void bloqueEter(Voz &v, float fd);
void bloquePolvo(Voz &v, float fd);
void lanzarGrano(Voz &v, float fd);
void renderGranos(Voz &v, float *__restrict L, float *__restrict R);
void renderMarea(Voz &v, float fd, float *__restrict L, float *__restrict R);
void renderEspiral(Voz &v, float fd, float *__restrict L, float *__restrict R);
void renderSub(Voz &v, float fd, float *__restrict L, float *__restrict R);
bool pasoEnvolvente(Voz &v);
void normalizarBanco(Voz &v, float suma2, float objetivo);

uint32_t contadorOrden = 0;
float envBuf[BLOQUE];                     // envolvente × nivel de la voz que se está calculando

void notaOn(int n) {
  const int pad = padPedido;
  int e = -1;
  for (int i = 0; i < NVOCES; i++) if (voces[i].activa && voces[i].nota == n && voces[i].pad == pad) { e = i; break; }
  int activas = 0; for (int i = 0; i < NVOCES; i++) activas += voces[i].activa;
  bool limitar = cargaCPU > 0.85f && activas >= 6;    // si el núcleo va lleno, se reemplaza una voz
  if (e < 0 && !limitar) for (int i = 0; i < NVOCES; i++) if (!voces[i].activa) { e = i; break; }
  if (e < 0) {                                        // robar: la más baja en cola, si no la más vieja
    float min = 2;
    for (int i = 0; i < NVOCES; i++) if (voces[i].et == 3 && voces[i].env < min) { min = voces[i].env; e = i; }
  }
  if (e < 0) {
    uint32_t viejo = UINT32_MAX;
    for (int i = 0; i < NVOCES; i++) if (voces[i].orden < viejo) { viejo = voces[i].orden; e = i; }
  }
  Voz &v = voces[e];
  bool nueva = !v.activa || v.pad != pad || v.nota != n;
  v.f = NOTA_BASE_HZ * exp2f(n / 12.0f);
  if (nueva) {
    v.env = 0; v.edad = 0; v.pad = pad;
    for (int h = 0; h < 8; h++) { v.ph[h] = azarU(); v.rc[h] = 2.0f * azar() - 1.0f; v.z[h] = 0; }
    v.phSub = 0; v.nh = 0;
    v.lfo[0] = (pad == AURORA) ? 0.0f : azar();       // la aurora siempre nace desde la fundamental
    v.lfo[1] = azar(); v.lfo[2] = azar();
    v.deriva = 2.0f * azar() - 1.0f; v.derivaObj = v.deriva; v.derivaCuenta = 0;
    v.fs1 = azar(); v.fs2 = azar(); v.lp1 = v.lp2 = 0; v.ultL = v.ultR = 0;
    for (int k = 0; k < 6; k++) v.apL[k] = v.apR[k] = 0;
    for (int g = 0; g < MAX_GRANOS; g++) v.granos[g].dt = 0;
    v.espera = 0.15f * azar();
  }
  v.kt = v.f > 220.0f ? powf(220.0f / v.f, 0.45f) : 1.0f;
  // el oído es muy sensible entre 2 y 4 kHz: sobre Do4 las notas bajan de a poco
  v.nivel = GAN_VOZ * PADS[pad].ganancia * (v.f > 262.0f ? powf(262.0f / v.f, 0.55f) : 1.0f);
  v.et = 1; v.nota = n; v.activa = true; v.pendiente = false; v.orden = contadorOrden++;
}

void notaOff(int n) {
  for (int i = 0; i < NVOCES; i++) {
    Voz &v = voces[i];
    if (v.activa && v.nota == n && v.et != 3) { if (sostenido) v.pendiente = true; else v.et = 3; }
  }
}

void soltarTodo() {
  for (int i = 0; i < NVOCES; i++) if (voces[i].activa) { voces[i].et = 3; voces[i].pendiente = false; }
}

// ataque cóncavo (rápido al principio, se posa al final) y cola exponencial
bool pasoEnvolvente(Voz &v) {
  float e = v.env; uint8_t et = v.et;
  const float a = cAtk, r = cRel, nv = v.nivel;
  for (int i = 0; i < BLOQUE; i++) {
    if (et == 1)      { e += (1.25f - e) * a; if (e >= 1) { e = 1; et = 2; } }
    else if (et == 3) { e -= e * r; }
    envBuf[i] = e * nv;
  }
  v.env = e; v.et = et;
  if (et == 3 && e < 0.0004f) { v.activa = false; v.et = 0; v.env = 0; return false; }
  return true;
}

// ---- banco de senos (AURORA, ETER y el colchón de POLVO) ----
void renderBanco(Voz &v, float *__restrict L, float *__restrict R) {
  const int nh = v.nh;
  for (int h = 0; h < nh; h++) {
    uint32_t ph = v.ph[h]; const uint32_t inc = v.inc[h];
    const float gl = v.gIzq[h], gr = v.gDer[h];
    for (int i = 0; i < BLOQUE; i++) {
      float s = tabla(ph) * envBuf[i]; ph += inc;
      L[i] += s * gl; R[i] += s * gr;
    }
    v.ph[h] = ph;
  }
}

void normalizarBanco(Voz &v, float suma2, float objetivo) {
  float norm = suma2 > 0 ? objetivo / sqrtf(suma2) : 0;
  for (int h = 0; h < v.nh; h++) { v.gIzq[h] *= norm; v.gDer[h] *= norm; }
}

// ---- AURORA ----
const float LOG2N[8]     = {0, 1, 1.585f, 2, 2.322f, 2.585f, 2.807f, 3};
const float DET_AUR[8]   = {0, 1.1f, -0.8f, 1.5f, -1.3f, 0.9f, -1.7f, 1.2f};          // cents
const float PAN_AUR_L[8] = {0.707f, 0.42f, 0.91f, 0.42f, 0.91f, 0.42f, 0.91f, 0.42f};  // impares izq., pares der.
const float PAN_AUR_R[8] = {0.707f, 0.91f, 0.42f, 0.91f, 0.42f, 0.91f, 0.42f, 0.91f};

void bloqueAurora(Voz &v, float fd) {
  const float lz = luzEf, mv = movEf;
  v.lfo[0] += (0.02f + 0.10f * mv) * DT_BLOQUE; if (v.lfo[0] >= 1) v.lfo[0] -= 1;
  const float pos = 1.0f + 6.0f * (0.5f - 0.5f * seno(v.lfo[0] + 0.25f));   // dónde está la ola: armónico 1..7
  const float caida = 1.9f - 1.1f * lz;                                     // oscuro 1/n^1.9 … brillante 1/n^0.8
  float suma2 = 0; int nh = 0;
  for (int h = 0; h < 8; h++) {
    float n = h + 1;
    float fh = fd * n * (1.0f + 0.000578f * DET_AUR[h]);
    if (fh > TOPE_HZ) break;
    float g = 1.0f;
    if (h > 0) {
      float d = n - pos;
      float ola = 1.0f / (1.0f + 0.45f * d * d);
      g = exp2f(-caida * LOG2N[h]) * (0.2f + 1.6f * ola);
      g *= 1.0f + 0.4f * mv * seno(v.edad * (0.13f + 0.07f * h) + 0.37f * h + v.lfo[2]);   // titila
    }
    v.inc[h] = incDe(fh);
    v.gIzq[h] = g * PAN_AUR_L[h]; v.gDer[h] = g * PAN_AUR_R[h];
    suma2 += g * g; nh++;
  }
  v.nh = nh;
  normalizarBanco(v, suma2, 0.55f);                    // mismo volumen aunque cambie el timbre
}

// ---- ETER ----
const float CENT_ETER[7] = {-7, -2.5f, 2.5f, 7, -4, 4, 0};
const float MUL_ETER[7]  = {1, 1, 1, 1, 2, 2, 3};
const float PAN_ETER_L[7] = {0.91f, 0.42f, 0.91f, 0.42f, 0.42f, 0.91f, 0.707f};
const float PAN_ETER_R[7] = {0.42f, 0.91f, 0.42f, 0.91f, 0.91f, 0.42f, 0.707f};

void bloqueEter(Voz &v, float fd) {
  const float lz = luzEf, mv = movEf;
  const float abre = 0.35f + 1.3f * mv;                // cuánto se separan los senos
  const float gOct = (0.12f + 0.4f * lz) * (0.7f + 0.3f * seno(v.edad * 0.05f + v.lfo[1]));
  const float gDoce = 0.2f * lz * lz;
  float suma2 = 0; int nh = 0;
  for (int h = 0; h < 7; h++) {
    float fh = fd * MUL_ETER[h] * (1.0f + 0.000578f * (CENT_ETER[h] * abre + v.rc[h]));
    if (fh > TOPE_HZ) break;
    float g = h < 4 ? 0.5f * (0.9f + 0.1f * seno(v.edad * (0.07f + 0.03f * h) + 0.25f * h)) : (h < 6 ? gOct : gDoce);
    v.inc[h] = incDe(fh);
    v.gIzq[h] = g * PAN_ETER_L[h]; v.gDer[h] = g * PAN_ETER_R[h];
    suma2 += g * g; nh++;
  }
  v.nh = nh;
  normalizarBanco(v, suma2, 0.5f);
}

// ---- POLVO ----
const float RAZON_GRANO[8] = {0.5f, 1, 2, 2, 3, 4, 6, 8};
#define GAN_GRANO 0.3f

void lanzarGrano(Voz &v, float fd) {
  int libre = -1;
  for (int g = 0; g < MAX_GRANOS; g++) if (v.granos[g].dt == 0) { libre = g; break; }
  if (libre < 0) return;
  int idx = (int)(8 * powf(azar(), 1.9f - 1.5f * luzEf)); if (idx > 7) idx = 7;   // más luz = granos más altos
  float r = RAZON_GRANO[idx];
  float fg = fd * r * (1.0f + 0.003f * (azar() - 0.5f));
  while (fg > 3200.0f) { fg *= 0.5f; r *= 0.5f; }
  float amp = (0.55f + 0.45f * azar()) / sqrtf(fmaxf(r, 1.0f)) * 16.0f * GAN_GRANO;
  float dur = (0.2f + 0.8f * azar()) * (1.5f - 0.9f * movEf);
  float pan = azar();
  Grano &g = v.granos[libre];
  g.ph = azarU(); g.inc = incDe(fg); g.t = 0; g.dt = 1.0f / (dur * SR);
  g.gl = amp * seno(pan * 0.25f + 0.25f); g.gr = amp * seno(pan * 0.25f);
}

void bloquePolvo(Voz &v, float fd) {
  v.inc[0] = incDe(fd);        v.gIzq[0] = v.gDer[0] = 0.3f * 0.707f;
  v.inc[1] = incDe(fd * 2.0f); v.gIzq[1] = v.gDer[1] = (0.05f + 0.1f * luzEf) * 0.707f;
  v.nh = 2;
  v.espera -= DT_BLOQUE * (1.5f + 8.0f * movEf);       // granos por segundo
  if (v.espera <= 0) { v.espera += 0.3f + 1.4f * azar(); lanzarGrano(v, fd); }
}

void renderGranos(Voz &v, float *__restrict L, float *__restrict R) {
  for (int k = 0; k < MAX_GRANOS; k++) {
    Grano &g = v.granos[k];
    if (g.dt == 0) continue;
    uint32_t ph = g.ph; const uint32_t inc = g.inc;
    float t = g.t; const float dt = g.dt, gl = g.gl, gr = g.gr;
    for (int i = 0; i < BLOQUE; i++) {
      if (t >= 1.0f) { g.dt = 0; break; }
      float w = t * (1.0f - t); w *= w;               // ventana suave (sin clic)
      float s = tabla(ph) * w * envBuf[i]; ph += inc; t += dt;
      L[i] += s * gl; R[i] += s * gr;
    }
    g.ph = ph; g.t = t;
  }
}

// ---- MAREA ----
void renderMarea(Voz &v, float fd, float *__restrict L, float *__restrict R) {
  const float lz = luzEf, mv = movEf;
  v.lfo[0] += (0.035f + 0.22f * mv) * DT_BLOQUE; if (v.lfo[0] >= 1) v.lfo[0] -= 1;
  v.lfo[1] += (0.017f + 0.05f * mv) * DT_BLOQUE; if (v.lfo[1] >= 1) v.lfo[1] -= 1;
  float ola = (seno(v.lfo[0]) + 0.3f * seno(2.0f * v.lfo[0] + 0.1f)) * (1.0f / 1.3f);   // sube lento, baja más rápido
  float florece = 1.0f - expf(-v.edad * 0.7f);
  float k = (0.6f + 2.6f * lz) * (1.0f + 0.55f * mv * ola) * (0.45f + 0.55f * florece) * v.kt;
  if (k < 0.3f) k = 0.3f;
  const float b = (0.06f + 0.3f * mv) * seno(v.lfo[1]);
  const float g = 0.42f / fmaxf(seno(0.25f * fminf(k, 1.0f)), 0.35f);
  const float c = 1.0f - expf(-2.0f * PI * fminf(fd * (1.5f + 2.2f * k), 6500.0f) / SR);
  const float des = 1.0f + 0.000578f * (1.5f + 3.0f * mv);
  const uint32_t inc1 = incDe(fd * des), inc2 = incDe(fd / des);
  const float q = 0.25f * k;
  uint32_t p1 = v.ph[0], p2 = v.ph[1];
  float dc1 = v.z[0], dc2 = v.z[1], a1 = v.z[2], b1 = v.z[3], a2 = v.z[4], b2 = v.z[5];
  for (int i = 0; i < BLOQUE; i++) {
    float x1 = tabla(p1), x2 = tabla(p2); p1 += inc1; p2 += inc2;
    float y1 = seno(q * (x1 + b)), y2 = seno(q * (x2 - b));   // pliegue: sin(π/2·k·x)
    dc1 += (y1 - dc1) * 0.0015f; y1 -= dc1;
    dc2 += (y2 - dc2) * 0.0015f; y2 -= dc2;
    a1 += (y1 - a1) * c; b1 += (a1 - b1) * c;
    a2 += (y2 - a2) * c; b2 += (a2 - b2) * c;
    float e = envBuf[i] * g;
    L[i] += b1 * e; R[i] += b2 * e;
  }
  v.ph[0] = p1; v.ph[1] = p2;
  v.z[0] = dc1; v.z[1] = dc2; v.z[2] = a1; v.z[3] = b1; v.z[4] = a2; v.z[5] = b2;
}

// ---- ESPIRAL ----
void renderEspiral(Voz &v, float fd, float *__restrict L, float *__restrict R) {
  const float lz = luzEf, mv = movEf;
  v.lfo[0] += (0.025f + 0.2f * mv) * DT_BLOQUE; if (v.lfo[0] >= 1) v.lfo[0] -= 1;
  const float aL = coefAllpass(160.0f * exp2f(2.0f + 2.0f * seno(v.lfo[0])));          // 160 Hz … 2,5 kHz
  const float aR = coefAllpass(160.0f * exp2f(2.0f + 2.0f * seno(v.lfo[0] + 0.25f)));  // un cuarto de vuelta después
  const float fb = 0.3f + 0.35f * mv;
  const float c = 1.0f - expf(-2.0f * PI * fminf(fd * (2.0f + 10.0f * lz), 6000.0f) / SR);
  const float dt1 = fd * 1.0012f / SR, dt2 = fd / 1.0012f / SR;
  const float inv1 = 1.0f / dt1, inv2 = 1.0f / dt2;
  float ph1 = v.fs1, ph2 = v.fs2, lp1 = v.lp1, lp2 = v.lp2, uL = v.ultL, uR = v.ultR;
  float *sL = v.apL, *sR = v.apR;
  for (int i = 0; i < BLOQUE; i++) {
    float o1 = sierra(ph1, dt1, inv1), o2 = sierra(ph2, dt2, inv2);
    ph1 += dt1; if (ph1 >= 1) ph1 -= 1;
    ph2 += dt2; if (ph2 >= 1) ph2 -= 1;
    lp1 += (o1 - lp1) * c; lp2 += (o2 - lp2) * c;
    float x = lp1 + fb * uL;
    for (int k = 0; k < 6; k++) { float y = aL * x + sL[k]; sL[k] = x - aL * y; x = y; }
    uL = x; float outL = lp1 + x;
    x = lp2 + fb * uR;
    for (int k = 0; k < 6; k++) { float y = aR * x + sR[k]; sR[k] = x - aR * y; x = y; }
    uR = x; float outR = lp2 + x;
    float e = envBuf[i] * 0.3f;
    L[i] += outL * e; R[i] += outR * e;
  }
  v.fs1 = ph1; v.fs2 = ph2; v.lp1 = lp1; v.lp2 = lp2; v.ultL = uL; v.ultR = uR;
}

// ---- sub-octava: solo en las notas graves (bajo ~400 Hz) ----
void renderSub(Voz &v, float fd, float *__restrict L, float *__restrict R) {
  float gs = 0.32f * fminf(fmaxf((500.0f - v.f) / 250.0f, 0.0f), 1.0f);
  if (gs <= 0) return;
  uint32_t ph = v.phSub; const uint32_t inc = incDe(fd * 0.5f);
  for (int i = 0; i < BLOQUE; i++) {
    float s = tabla(ph) * envBuf[i] * gs; ph += inc;
    L[i] += s; R[i] += s;
  }
  v.phSub = ph;
}

void renderVoz(Voz &v, float *__restrict L, float *__restrict R) {
  if (!pasoEnvolvente(v)) return;
  v.edad += DT_BLOQUE;
  if (--v.derivaCuenta <= 0) { v.derivaObj = 2.0f * azar() - 1.0f; v.derivaCuenta = 200 + azarU() % 600; }
  v.deriva += (v.derivaObj - v.deriva) * 0.004f;       // deriva analógica: cambia de rumbo cada 0,4–1,6 s
  const float fd = v.f * (1.0f + DERIVA_CENTS * 0.000578f * v.deriva);
  switch (v.pad) {
    case AURORA:  bloqueAurora(v, fd); renderBanco(v, L, R); break;
    case ETER:    bloqueEter(v, fd);   renderBanco(v, L, R); break;
    case MAREA:   renderMarea(v, fd, L, R); break;
    case POLVO:   bloquePolvo(v, fd);  renderBanco(v, L, R); renderGranos(v, L, R); break;
    case ESPIRAL: renderEspiral(v, fd, L, R); break;
  }
  if (subOn) renderSub(v, fd, L, R);
}

// ============================================================
//  TECLAS → NOTAS (escala Mi y acordes)
// ============================================================
#define NOTA_MIN -24                    // Do1
#define NOTA_MAX 60                     // Do8
// lleva cada nota a la más cercana de Mi mayor hexatónica (empates hacia arriba). 0 = Do
const int8_t AJUSTE_MI[12] = {+1, 0, -1, +1, 0, +1, 0, +1, 0, 0, +1, 0};
uint8_t cuenta[NOTA_MAX - NOTA_MIN + 1];
int8_t notasTecla[N_TECLAS][3]; uint8_t nNotasTecla[N_TECLAS];

int ajustarNota(int m, bool esc) {
  if (esc) m += AJUSTE_MI[((m % 12) + 12) % 12];
  while (m > NOTA_MAX) m -= 12;
  while (m < NOTA_MIN) m += 12;
  return m;
}

void teclaOn(int k, int desp, int ac, bool esc) {
  static const int8_t INTERVALO[3] = {0, 7, 14};
  uint8_t n = 0;
  for (int j = 0; j <= ac; j++) {
    int m = ajustarNota(k + desp + INTERVALO[j], esc);
    bool repetida = false;
    for (int q = 0; q < n; q++) if (notasTecla[k][q] == m) repetida = true;
    if (repetida) continue;
    notasTecla[k][n++] = m;
    if (cuenta[m - NOTA_MIN]++ == 0) notaOn(m);
  }
  nNotasTecla[k] = n;
}

void teclaOff(int k) {
  for (int q = 0; q < nNotasTecla[k]; q++) {
    int m = notasTecla[k][q];
    uint8_t &c = cuenta[m - NOTA_MIN];
    if (c > 0 && --c == 0) notaOff(m);
  }
  nNotasTecla[k] = 0;
}

// ============================================================
//  EFECTOS
// ============================================================
// ensemble estéreo
#define LCH 1024
float bufChL[LCH], bufChR[LCH]; int posCh = 0;
static inline float leerBuf(const float *b, int pos, float d, int mask) {
  float rp = pos - d; if (rp < 0) rp += mask + 1;
  int i0 = (int)rp; float fr = rp - i0; int i1 = (i0 + 1) & mask;
  return b[i0] + fr * (b[i1] - b[i0]);
}

// reverb: 4 allpass de difusión + red de 8 retardos modulados (matriz de Householder)
#define NLR 8
#define MARGEN_REV 24
const int LARGO_REV[NLR] = {1693, 1949, 2207, 2503, 2843, 3121, 3469, 3803};
float memRev[1693 + 1949 + 2207 + 2503 + 2843 + 3121 + 3469 + 3803 + NLR * MARGEN_REV];
float *linRev[NLR]; int tamRev[NLR], wRev[NLR]; float lpRev[NLR], gRev[NLR], dRev[NLR];
const float SIGNO_REV[NLR] = {1, -1, 1, -1, -1, 1, -1, 1};

const int LARGO_AP[4] = {142, 107, 379, 277};
float memAp[142 + 107 + 379 + 277]; float *bufAp[4]; int posAp[4];
static inline float allpass(float x, float *buf, int len, int &pos) {
  float b = buf[pos]; float y = -0.6f * x + b;
  buf[pos] = x + 0.6f * y; if (++pos >= len) pos = 0;
  return y;
}

// shimmer: transpositor de dos cabezas sobre la cola de la reverb
#define LSH 4096
#define VENTANA_SH 2048.0f
float bufSh[LSH]; int posSh = 0; float faseSh = 0, lpSh = 0, hpSh = 0;

void iniciarEfectos() {
  float *p = memRev;
  for (int q = 0; q < NLR; q++) { linRev[q] = p; tamRev[q] = LARGO_REV[q] + MARGEN_REV; p += tamRev[q]; wRev[q] = 0; dRev[q] = LARGO_REV[q]; }
  float *a = memAp;
  for (int k = 0; k < 4; k++) { bufAp[k] = a; a += LARGO_AP[k]; posAp[k] = 0; }
}
void limpiarEfectos() {
  memset(memRev, 0, sizeof(memRev)); memset(lpRev, 0, sizeof(lpRev)); memset(memAp, 0, sizeof(memAp));
  memset(bufChL, 0, sizeof(bufChL)); memset(bufChR, 0, sizeof(bufChR)); memset(bufSh, 0, sizeof(bufSh));
  lpSh = hpSh = 0;
}

// ============================================================
//  TAREA DE AUDIO (núcleo 0)
// ============================================================
I2SClass i2s;
portMUX_TYPE muxTeclas = portMUX_INITIALIZER_UNLOCKED;
uint64_t teclasCompartidas = 0;
void publicarTeclas(uint64_t m) { portENTER_CRITICAL(&muxTeclas); teclasCompartidas = m; portEXIT_CRITICAL(&muxTeclas); }
uint64_t tomarTeclas() { portENTER_CRITICAL(&muxTeclas); uint64_t m = teclasCompartidas; portEXIT_CRITICAL(&muxTeclas); return m; }

void tareaAudio(void *) {
  static float L[BLOQUE], R[BLOQUE];
  static int16_t salida[BLOQUE * 2];
  uint64_t antes = 0;
  bool sostAntes = false, escAntes = escalaMi;
  int octAntes = 0, trAntes = 0, acAntes = 0;
  float ataqueUsado = -1, colaUsada = -1, espacioUsado = -1; bool heladoUsado = false;
  float olaPh = 0, revPh = 0;
  float lfo1S = 0, lfo1C = 1, lfo2S = 0, lfo2C = 1;
  const float W1 = 2 * PI * 0.27f / SR, W2 = 2 * PI * 0.83f / SR;
  const float ciclosBloque = (float)BLOQUE / SR * getCpuFrequencyMhz() * 1e6f;
  const float C_SH_LP = 1.0f - expf(-2.0f * PI * 2500.0f / SR);
  const float C_SH_HP = 1.0f - expf(-2.0f * PI * 250.0f / SR);
  const float C_TONO = 1.0f - expf(-2.0f * PI * TONO_HZ / SR);
  const float C_BAJO = 1.0f - expf(-2.0f * PI * 180.0f / SR);

  for (;;) {
    uint32_t t0 = ESP.getCycleCount();

    float at = ataqueSeg, co = colaSeg;
    if (at != ataqueUsado) { ataqueUsado = at; cAtk = 1.609f / (at * SR); }
    if (co != colaUsada)   { colaUsada = co; cRel = 1.0f - expf(-6.9f / (co * SR)); }

    if (panico) {
      for (int i = 0; i < NVOCES; i++) { voces[i].activa = false; voces[i].et = 0; }
      memset(cuenta, 0, sizeof(cuenta)); memset(nNotasTecla, 0, sizeof(nNotasTecla));
      limpiarEfectos(); antes = 0; panico = false;
    }

    // cambio de octava, tono, acorde o escala: suelta todo y vuelve a leer las teclas
    int oc = octava, tr = transp, ac = modoAcorde; bool es = escalaMi;
    if (oc != octAntes || tr != trAntes || ac != acAntes || es != escAntes) {
      soltarTodo(); memset(cuenta, 0, sizeof(cuenta)); memset(nNotasTecla, 0, sizeof(nNotasTecla));
      antes = 0; octAntes = oc; trAntes = tr; acAntes = ac; escAntes = es;
    }
    const int desp = 12 * oc + tr;

    uint64_t ahora = tomarTeclas();
    uint64_t cambios = ahora ^ antes;
    while (cambios) {
      int n = __builtin_ctzll(cambios); cambios &= cambios - 1;
      if (ahora & (1ULL << n)) teclaOn(n, desp, ac, es); else teclaOff(n);
    }
    antes = ahora;

    bool sost = sostenido;
    if (sostAntes && !sost)                             // se soltó el pedal
      for (int i = 0; i < NVOCES; i++)
        if (voces[i].activa && voces[i].pendiente) { voces[i].et = 3; voces[i].pendiente = false; }
    sostAntes = sost;

    // ---- respiro: una ola de ~41 s que mueve la luz y la reverb ----
    float ola = 0;
    if (respiro) { olaPh += DT_BLOQUE / 41.0f; if (olaPh >= 1) olaPh -= 1; ola = seno(olaPh); }
    luzEf = fminf(fmaxf(luz + 0.2f * ola, 0.0f), 1.0f);
    movEf = movimiento;

    // ---- voces ----
    memset(L, 0, sizeof(L)); memset(R, 0, sizeof(R));
    int sonando = 0;
    for (int i = 0; i < NVOCES; i++) if (voces[i].activa) { renderVoz(voces[i], L, R); sonando++; }
    vocesSonando = sonando;

    // ---- parámetros de efectos del bloque ----
    const float an = ancho;
    const float wetCh = 0.6f * an, dryCh = 1.0f - 0.3f * an, lado = 1.0f + 0.6f * an;
    const float esp = espacio; const bool hel = congelar;
    if (esp != espacioUsado || hel != heladoUsado) {
      espacioUsado = esp; heladoUsado = hel;
      float t60 = 3.0f + 12.0f * esp;
      for (int q = 0; q < NLR; q++) gRev[q] = hel ? 0.9998f : powf(10.0f, -3.0f * LARGO_REV[q] / (t60 * SR));
    }
    const float amort = hel ? 1.0f : 0.45f;
    const float humedo = (0.2f + 0.65f * esp) * (1.0f + 0.12f * ola);
    const float seco = 1.0f - 0.3f * esp;
    const float envioSh = hel ? 0.0f : 0.45f * shimmer;
    const float pasoSh = ((shimmerQuinta ? 1.4983f : 2.0f) - 1.0f) / VENTANA_SH;
    revPh += DT_BLOQUE; if (revPh > 1000.0f) revPh -= 1000.0f;
    for (int q = 0; q < NLR; q++)                      // las líneas se estiran apenas: sin timbre metálico
      dRev[q] = LARGO_REV[q] - 10.0f + 7.0f * seno(revPh * (0.07f + 0.017f * q) + 0.13f * q);
    const float volFinal = 30000 * VOLUMEN * volumen;

    for (int i = 0; i < BLOQUE; i++) {
      float l = L[i], r = R[i];

      // ensemble: dos LFO lentos por lado
      bufChL[posCh] = l; bufChR[posCh] = r;
      float n1 = lfo1S + W1 * lfo1C; lfo1C -= W1 * n1; lfo1S = n1;
      float n2 = lfo2S + W2 * lfo2C; lfo2C -= W2 * n2; lfo2S = n2;
      float tl = leerBuf(bufChL, posCh, 384 + 80 * lfo1S + 13 * lfo2S, LCH - 1);
      float tr2 = leerBuf(bufChR, posCh, 384 + 80 * lfo1C - 13 * lfo2C, LCH - 1);
      posCh = (posCh + 1) & (LCH - 1);
      l = l * dryCh + tl * wetCh; r = r * dryCh + tr2 * wetCh;
      float m = (l + r) * 0.5f, s = (l - r) * 0.5f * lado;
      l = m + s; r = m - s;

      // reverb
      float x = (l + r) * 0.5f + 1e-18f;
      for (int k = 0; k < 4; k++) x = allpass(x, bufAp[k], LARGO_AP[k], posAp[k]);
      float o[NLR], suma = 0;
      for (int q = 0; q < NLR; q++) {
        float rp = wRev[q] - dRev[q]; if (rp < 0) rp += tamRev[q];
        int i0 = (int)rp; float fr = rp - i0; int i1 = i0 + 1; if (i1 >= tamRev[q]) i1 = 0;
        float v = linRev[q][i0] + fr * (linRev[q][i1] - linRev[q][i0]);
        lpRev[q] += (v - lpRev[q]) * amort;
        o[q] = lpRev[q]; suma += o[q];
      }
      float revL = (o[0] + o[2] + o[4] + o[6]) * 0.25f, revR = (o[1] + o[3] + o[5] + o[7]) * 0.25f;

      // shimmer: la cola sube una octava (o una quinta), filtrada, y vuelve a entrar
      bufSh[posSh] = revL + revR;
      faseSh += pasoSh; if (faseSh >= 1) faseSh -= 1;
      float p2 = faseSh + 0.5f; if (p2 >= 1) p2 -= 1;
      float w1 = seno(faseSh * 0.5f); w1 *= w1;
      float sh = leerBuf(bufSh, posSh, 4 + (1 - faseSh) * VENTANA_SH, LSH - 1) * w1 +
                 leerBuf(bufSh, posSh, 4 + (1 - p2) * VENTANA_SH, LSH - 1) * (1 - w1);
      posSh = (posSh + 1) & (LSH - 1);
      lpSh += (sh - lpSh) * C_SH_LP; hpSh += (lpSh - hpSh) * C_SH_HP;
      float entrada = (hel ? 0.0f : x) + envioSh * (lpSh - hpSh);

      const float hh = 0.25f * suma;
      for (int q = 0; q < NLR; q++) {
        linRev[q][wRev[q]] = entrada * SIGNO_REV[q] * 0.5f + gRev[q] * (o[q] - hh);
        if (++wRev[q] >= tamRev[q]) wRev[q] = 0;
      }
      l = l * seco + humedo * revL;
      r = r * seco + humedo * revR;

      // graves, limitador, saturación suave y tono
      bajoL += (l - bajoL) * C_BAJO; bajoR += (r - bajoR) * C_BAJO;
      l += GRAVES * bajoL; r += GRAVES * bajoR;
      float pico = fmaxf(fabsf(l), fabsf(r));
      if (pico > limEnv) limEnv = pico; else limEnv += (pico - limEnv) * 0.00011f;
      float objetivo = limEnv > UMBRAL_LIM ? UMBRAL_LIM / limEnv : 1.0f;
      limGan += (objetivo - limGan) * (objetivo < limGan ? 0.04f : 0.0002f);
      l *= limGan; r *= limGan;
      if (limGan < limMinBloque) limMinBloque = limGan;
      l = fminf(fmaxf(l, -1.5f), 1.5f); r = fminf(fmaxf(r, -1.5f), 1.5f);
      l = l - 0.148148f * l * l * l;
      r = r - 0.148148f * r * r * r;
      tonoL += (l - tonoL) * C_TONO; tonoR += (r - tonoR) * C_TONO;
      salida[2 * i]     = (int16_t)(tonoL * volFinal);
      salida[2 * i + 1] = (int16_t)(tonoR * volFinal);
    }

    if (limMinBloque < limMin) limMin = limMinBloque;
    limMinBloque = 1;
    cargaCPU = (ESP.getCycleCount() - t0) / ciclosBloque;
    i2s.write((uint8_t *)salida, sizeof(salida));
  }
}

// ============================================================
//  TECLADO (MCP23017)
// ============================================================
#define R_IODIR 0x00
#define R_IPOL  0x02
#define R_GPPU  0x0C
#define R_GPIO  0x12
#define R_OLAT  0x14
#define N_LINEAS 15
#define MASCARA  0x7FFF

uint8_t MCP_ADDR = 0x20;
bool hayOled = false, hayMcp = false;

bool mcpEscribir16(uint8_t reg, uint16_t v) {
  Wire.beginTransmission(MCP_ADDR);
  Wire.write(reg); Wire.write(v & 0xFF); Wire.write(v >> 8);
  return Wire.endTransmission() == 0;
}
bool mcpLeer16(uint8_t reg, uint16_t &v) {
  Wire.beginTransmission(MCP_ADDR); Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)MCP_ADDR, (uint8_t)2) != 2) return false;
  v = Wire.read(); v |= (uint16_t)Wire.read() << 8;
  return true;
}
bool iniciarMcp() {
  bool hay = false;
  for (uint8_t a = 0x20; a <= 0x27 && !hay; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { MCP_ADDR = a; hay = true; }
  }
  return hay && mcpEscribir16(R_IPOL, 0) && mcpEscribir16(R_OLAT, 0) &&
         mcpEscribir16(R_GPPU, 0xFFFF) && mcpEscribir16(R_IODIR, 0xFFFF);
}

uint16_t unidas[N_LINEAS];
uint16_t pegadasGnd = 0;

bool escanearTeclado() {
  uint16_t g;
  if (!mcpEscribir16(R_IODIR, 0xFFFF)) return false;
  delayMicroseconds(30);
  if (!mcpLeer16(R_GPIO, g)) return false;
  pegadasGnd = ~g & MASCARA;
  for (uint8_t d = 0; d < N_LINEAS; d++) {
    unidas[d] = 0;
    if (pegadasGnd & (1 << d)) continue;
    mcpEscribir16(R_IODIR, 0xFFFF & ~(1 << d));
    delayMicroseconds(30);
    if (!mcpLeer16(R_GPIO, g)) return false;
    unidas[d] = ~g & MASCARA & ~(1 << d) & ~pegadasGnd;
  }
  mcpEscribir16(R_IODIR, 0xFFFF);
  return true;
}

// Matriz medida el 2026-11-17: filas = cables 10..15 (8 teclas cada una) y 9 (tecla 49);
// columnas = cables 8,7,6,5,4,3,2,1 de grave a agudo.
const uint8_t CABLE_FILA[7] = {10, 11, 12, 13, 14, 15, 9};
const uint8_t CABLE_COL[8]  = {8, 7, 6, 5, 4, 3, 2, 1};
uint8_t lineaDeCable(uint8_t c) { return TECLADO_INVERTIDO ? N_LINEAS - c : c - 1; }

uint64_t leerMatriz() {
  uint64_t m = 0;
  for (int f = 0; f < 7; f++) {
    uint8_t lf = lineaDeCable(CABLE_FILA[f]);
    for (int cc = 0; cc < 8; cc++) {
      int n = f * 8 + cc;
      if (n >= N_TECLAS) break;
      uint8_t lc = lineaDeCable(CABLE_COL[cc]);
      if ((unidas[lf] & (1 << lc)) || (unidas[lc] & (1 << lf))) m |= 1ULL << n;
    }
  }
  return m;
}

// ============================================================
//  PLACA CONTROL
// ============================================================
char aviso[22] = ""; uint32_t tAviso = 0;
void avisar(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt); vsnprintf(aviso, sizeof(aviso), fmt, ap); va_end(ap);
  tAviso = millis();
  Serial.printf("> %s\n", aviso);
}
void avisarSeg(const char *nombre, float s) {
  if (s < 1.0f) avisar("%s %dms", nombre, (int)(s * 1000)); else avisar("%s %.1fs", nombre, s);
}

void aplicarPot(int c, float u, bool mostrar) {          // u = 0..1
  switch (c) {
    case 0: luz = u; if (mostrar) avisar("LUZ %d%%", (int)(u * 100)); break;
    case 1: movimiento = u; if (mostrar) avisar("MOVIMIENTO %d%%", (int)(u * 100)); break;
    case 2: ataqueSeg = 0.03f * powf(8.0f / 0.03f, u); if (mostrar) avisarSeg("ATAQUE", ataqueSeg); break;
    case 3: colaSeg = 0.4f * powf(40.0f, u); if (mostrar) avisarSeg("COLA", colaSeg); break;
    case 4: ancho = u; if (mostrar) avisar("ANCHO %d%%", (int)(u * 100)); break;
    case 5: shimmer = u < 0.03f ? 0 : u; if (mostrar) avisar("SHIMMER %d%%", (int)(shimmer * 100)); break;
    case 6: espacio = u; if (mostrar) avisar("ESPACIO %d%%", (int)(u * 100)); break;
    case 7: volumen = u < 0.02f ? 0 : powf(10.0f, (u - 1) * 2); if (mostrar) avisar("VOLUMEN %d%%", (int)(u * 100)); break;
  }
}

void cambiarTransp(int t) { transp = t < -12 ? -12 : (t > 12 ? 12 : t); avisar("TRANSP %+d", (int)transp); }
void cambiarCongelar() { congelar = !congelar; avisar(congelar ? "CONGELADO" : "DESCONGELADO"); }

void apretarSwitch(int s) {                                // s = 1..16
  if (s <= N_PADS) { padPedido = s - 1; avisar("%s", PADS[s - 1].nombre); return; }
  switch (s) {
    case 6:  subOn = !subOn; avisar(subOn ? "SUB SI" : "SUB NO"); break;
    case 7:  modoAcorde = (modoAcorde + 1) % 3; avisar("ACORDE %s", NOMBRE_ACORDE[modoAcorde]); break;
    case 8:  escalaMi = !escalaMi; avisar(escalaMi ? "ESCALA MI" : "ESCALA LIBRE"); break;
    case 9:  sostenido = !sostenido; avisar("SOST %s", sostenido ? "SI" : "NO"); break;
    case 10: if (octava > -2) octava = octava - 1; avisar("OCTAVA %+d", (int)octava); break;
    case 11: if (octava < 2) octava = octava + 1; avisar("OCTAVA %+d", (int)octava); break;
    case 12: cambiarCongelar(); break;
    case 13: respiro = !respiro; avisar(respiro ? "RESPIRO SI" : "RESPIRO NO"); break;
    case 14: cambiarTransp(0); break;
    case 15: shimmerQuinta = !shimmerQuinta; avisar(shimmerQuinta ? "SHIMMER QUINTA" : "SHIMMER OCTAVA"); break;
    case 16: sostenido = false; congelar = false; panico = true; avisar("SILENCIO"); break;
  }
}

void leerControl(bool inicio) {
  static float potFilt[8]; static float potAplicado[8];
  static uint8_t f1Est[8], f2Est[8], f1Cuenta[8], f2Cuenta[8];
  for (int c = 0; c < 8; c++) {
    for (int i = 0; i < 3; i++) digitalWrite(SEL_MUX[i], (COL_CH[c] >> i) & 1);
    delayMicroseconds(60);
#if POTS_SOLDADOS
    analogRead(PIN_POT); analogRead(PIN_POT);
    float v = 0; for (int k = 0; k < 4; k++) v += analogRead(PIN_POT); v *= 0.25f;
    if (inicio) { potFilt[c] = v; potAplicado[c] = v; aplicarPot(c, fminf(fmaxf((v - 20) / 4050.0f, 0.0f), 1.0f), false); }
    else {
      potFilt[c] += (v - potFilt[c]) * 0.25f;
      if (fabsf(potFilt[c] - potAplicado[c]) > 70) {
        potAplicado[c] = potFilt[c];
        aplicarPot(c, fminf(fmaxf((potFilt[c] - 20) / 4050.0f, 0.0f), 1.0f), true);
      }
    }
#endif
    uint8_t a = !digitalRead(PIN_BT1), b = !digitalRead(PIN_BT2);
    if (inicio) { f1Est[c] = a; f2Est[c] = b; continue; }
    if (a != f1Est[c]) { if (++f1Cuenta[c] >= 2) { f1Est[c] = a; f1Cuenta[c] = 0; if (a) apretarSwitch(c + 1); } } else f1Cuenta[c] = 0;
    if (b != f2Est[c]) { if (++f2Cuenta[c] >= 2) { f2Est[c] = b; f2Cuenta[c] = 0; if (b) apretarSwitch(c + 9); } } else f2Cuenta[c] = 0;
  }
}

// ============================================================
//  ENCODER
// ============================================================
volatile int32_t encCuentas = 0;
volatile uint8_t encEstado = 0;
static const int8_t TABLA_ENC[16] = {0,-1,1,0, 1,0,0,-1, -1,0,0,1, 0,1,-1,0};
void IRAM_ATTR isrEncoder() {
  uint8_t s = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  encEstado = ((encEstado << 2) | s) & 0x0F;
  encCuentas += TABLA_ENC[encEstado];
}

// ============================================================
//  OLED (sin tildes: la fuente de la pantalla no las trae)
// ============================================================
Adafruit_SSD1306 oled(128, 64, &Wire, -1);

void dibujar() {
  if (!hayOled) return;
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  const int p = padPedido;
  oled.setTextSize(2); oled.setCursor(0, 0); oled.print(PADS[p].nombre);
  oled.setTextSize(1); oled.setCursor(110, 0); oled.printf("%d/%d", p + 1, N_PADS);
  oled.setCursor(0, 19); oled.print(PADS[p].lema);
  oled.setCursor(0, 30); oled.printf("LUZ %d%%  MOV %d%%", (int)(luz * 100), (int)(movimiento * 100));
  oled.setCursor(0, 41);
  oled.printf("%s %s%s", NOMBRE_ACORDE[modoAcorde], escalaMi ? "MI" : "LIBRE", subOn ? " SUB" : "");
  if (octava || transp) oled.printf(" %+d", (int)(12 * octava + transp));
  if (!hayMcp) { oled.setCursor(0, 54); oled.print("TECLADO NO RESPONDE"); }
  else {
    int x = 0;
    if (sostenido) { oled.fillRect(x, 53, 29, 11, SSD1306_WHITE); oled.setTextColor(SSD1306_BLACK); }
    oled.setCursor(x + 3, 55); oled.print("SOST"); oled.setTextColor(SSD1306_WHITE);
    x = 33;
    if (congelar) { oled.fillRect(x, 53, 35, 11, SSD1306_WHITE); oled.setTextColor(SSD1306_BLACK); }
    oled.setCursor(x + 3, 55); oled.print("HIELO"); oled.setTextColor(SSD1306_WHITE);
    oled.setCursor(80, 55); oled.printf("CPU %2d%%", (int)(cargaCPU * 100));
  }
  if (aviso[0] && millis() - tAviso < 1200) {
    oled.fillRect(0, 18, 128, 30, SSD1306_BLACK);
    oled.drawRect(0, 18, 128, 30, SSD1306_WHITE);
    int largo = strlen(aviso), tam = largo * 12 <= 120 ? 2 : 1;
    oled.setTextSize(tam);
    oled.setCursor((128 - largo * 6 * tam) / 2, tam == 2 ? 26 : 29);
    oled.print(aviso);
    oled.setTextSize(1);
  }
  oled.display();
}

// ============================================================
//  SETUP / LOOP
// ============================================================
void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 1500) delay(10);
  Serial.println("\n=== PADS MAGICOS CEREBRO ===");

  for (int i = 0; i <= TAB; i++) SENO[i] = sinf(2 * PI * i / TAB);
  iniciarEfectos(); limpiarEfectos();
  semilla ^= esp_random() | 1;

  pinMode(ENC_A, INPUT_PULLUP); pinMode(ENC_B, INPUT_PULLUP); pinMode(ENC_SW, INPUT_PULLUP);
  pinMode(BTN_1, INPUT_PULLUP); pinMode(BTN_2, INPUT_PULLUP);
  for (int i = 0; i < 3; i++) pinMode(SEL_MUX[i], OUTPUT);
  pinMode(PIN_BT1, INPUT_PULLUP); pinMode(PIN_BT2, INPUT_PULLUP);
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_POT, ADC_11db);
  leerControl(true);
  encEstado = (digitalRead(ENC_A) << 1) | digitalRead(ENC_B);
  attachInterrupt(ENC_A, isrEncoder, CHANGE);
  attachInterrupt(ENC_B, isrEncoder, CHANGE);

  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  for (uint8_t a : {0x3C, 0x3D}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0 && oled.begin(SSD1306_SWITCHCAPVCC, a)) { hayOled = true; break; }
  }
  hayMcp = iniciarMcp();
  Serial.printf("OLED %s | MCP23017 %s\n", hayOled ? "OK" : "--", hayMcp ? "OK" : "NO RESPONDE");

  i2s.setPins(I2S_BCK, I2S_LCK, I2S_DIN);
  if (!i2s.begin(I2S_MODE_STD, SR, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO))
    Serial.println("DAC: no pude iniciar I2S");

  xTaskCreatePinnedToCore(tareaAudio, "audio", 8192, nullptr, 10, nullptr, 0);
  Serial.println("B1 = pad · B2 = congelar · encoder = transponer · pulsador = sostenido");
  Serial.println("Control: P1 luz · P2 movimiento · P3 ataque · P4 cola · P5 ancho · P6 shimmer · P7 espacio · P8 volumen");
}

void loop() {
  static uint64_t estable = 0, bajosAnt = 0;
  static uint32_t tReintento = 0, tOled = 0, tLog = 0;
  static bool sucio = true;

  // ---- teclado: apretar suena al tiro; soltar pide 2 lecturas seguidas (antirrebote) ----
  if (!hayMcp) {
    if (millis() - tReintento > 1000) { tReintento = millis(); hayMcp = iniciarMcp(); sucio = true; }
  } else if (!escanearTeclado()) {
    hayMcp = false; estable = 0; publicarTeclas(0); sucio = true;
    Serial.println("MCP23017 dejo de responder.");
  } else {
    uint64_t raw = leerMatriz();
    uint64_t nuevas = raw & ~estable;
    uint64_t bajos = estable & ~raw;
    uint64_t sueltas = bajos & bajosAnt;
    bajosAnt = bajos;
    estable = (estable | nuevas) & ~sueltas;
    if (nuevas | sueltas) publicarTeclas(estable);
  }

  // ---- botones y encoder ----
  static bool swAnt = false, b1Ant = false, b2Ant = false;
  static uint32_t tBoton = 0;
  bool sw = !digitalRead(ENC_SW), b1 = !digitalRead(BTN_1), b2 = !digitalRead(BTN_2);

  noInterrupts(); int32_t c = encCuentas; interrupts();
  static int32_t pasosAnt = 0;
  int32_t pasos = c / 4;
  if (pasos != pasosAnt) { cambiarTransp(transp + (pasos - pasosAnt)); pasosAnt = pasos; sucio = true; }

  if (millis() - tBoton > 30) {
    if (sw && !swAnt) { sostenido = !sostenido; sucio = true; tBoton = millis(); }
    if (b1 && !b1Ant) { padPedido = (padPedido + 1) % N_PADS; avisar("%s", PADS[padPedido].nombre); sucio = true; tBoton = millis(); }
    if (b2 && !b2Ant) { cambiarCongelar(); sucio = true; tBoton = millis(); }
    swAnt = sw; b1Ant = b1; b2Ant = b2;
  }

  // ---- placa Control ----
  static uint32_t tControl = 0;
  if (millis() - tControl >= 15) {
    tControl = millis();
    uint32_t avisoAntes = tAviso;
    leerControl(false);
    if (tAviso != avisoAntes) sucio = true;
  }
  static bool avisoVisible = false;
  bool av = aviso[0] && millis() - tAviso < 1200;
  if (av != avisoVisible) { avisoVisible = av; sucio = true; }

  // ---- pantalla: solo cuando cambia algo (redibujar frena el teclado) ----
  if (sucio && millis() - tOled > 120) { tOled = millis(); sucio = false; dibujar(); }

  if (millis() - tLog > 2000) {
    tLog = millis();
    float lm = limMin; limMin = 1;
    Serial.printf("[%s] luz %d%% mov %d%% | voces %d  CPU audio %d%% | limitador %.1f dB\n",
                  PADS[padPedido].nombre, (int)(luz * 100), (int)(movimiento * 100),
                  (int)vocesSonando, (int)(cargaCPU * 100), 20 * log10f(lm));
  }
}
