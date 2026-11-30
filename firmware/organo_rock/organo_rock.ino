// ============================================================
//  ÓRGANO ROCK — placa Cerebro v6 (sintetizador de madera)
//  Para tocar solos de órgano rock de los 70: órgano de ruedas fónicas (9 barras como
//  un Hammond) con percusión y «click» de tecla, saturado como un amplificador a válvulas
//  y girando en un Leslie (lento / rápido, con la aceleración del motor de verdad).
//  Trae además una voz solista tipo guitarra saturada (monofónica, con glissando).
//
//  Pensado para solos rápidos:
//    · la nota entra apenas se aprieta la tecla (sin antirrebote al apretar)
//    · la pantalla NO se redibuja al tocar notas (cada redibujo frena el teclado ~25 ms);
//      solo cambia cuando mueves un control
//    · ataque de 3 ms y cola corta, regulable con P7
//
//  MODO GUÍA (S8): la pantalla muestra la próxima nota y avanza cuando la tocas bien.
//  Escribe las notas del solo en GUIA_TEXTO (más abajo), sacadas de tu partitura o
//  tablatura. Trae de ejemplo un ejercicio de escala para probar.
//
//  Controles de la Cerebro:
//    B1 = siguiente sonido          B2 = Leslie lento ↔ rápido
//    encoder = transponer (±12 semitonos)       pulsador del encoder = sostenido
//
//  Placa Control, de izquierda a derecha:
//    P1 DRIVE   P2 TONO   P3 PERCUSIÓN   P4 CLICK   P5 LESLIE   P6 REVERB   P7 COLA   P8 VOLUMEN
//    S1–S4  ROCK · LLENO · SUAVE · LEAD
//    S5  percusión 2ª ↔ 3ª armónica     S6  Leslie lento ↔ rápido     S7  Leslie sí / no
//    S8  modo guía sí / no              S9  sostenido
//    S10 octava −    S11 octava +       S12 guía: al principio        S13 guía: una nota atrás
//    S14 transposición a 0              S15 (libre)                   S16 pánico (silencio)
//
//  Compilar con «USB CDC On Boot: Enabled». El audio corre en el núcleo 0
//  y el teclado, los controles y la OLED en el loop (núcleo 1).
// ============================================================
#pragma GCC optimize("O2")
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ESP_I2S.h>
#include <math.h>
#include <ctype.h>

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
#define SR        44100
#define BLOQUE    64
#define NVOCES    10
#define NOTA_BASE_HZ 130.81f    // Do3 en la tecla más grave
#define N_TECLAS  49

// ============================================================
//  GUÍA: escribe aquí las notas, separadas por espacios (las barras | y comas se ignoran).
//  Vale en español (Do Re Mi Fa Sol La Si) o en inglés (C D E F G A B), con # o b y la
//  octava: Do4 = C4 = do central (261,6 Hz). La tecla más grave del teclado es Do3.
//  Si una nota queda fuera del teclado, usa S10/S11 (octava) o el encoder (transponer).
// ============================================================
const char GUIA_TEXTO[] =
  // Ejemplo: escala de Sol menor armónica (sube y baja) y arpegio de Sol menor.
  // Reemplázalo por las notas del solo.
  "Sol3 La3 Sib3 Do4 Re4 Mib4 Fa#4 Sol4 | Fa#4 Mib4 Re4 Do4 Sib3 La3 Sol3 | "
  "Sol3 Sib3 Re4 Sol4 Sib4 Re5 Sol5 | Re5 Sib4 Sol4 Re4 Sib3 Sol3";

// ============================================================
//  SONIDOS
// ============================================================
struct Registro {
  const char *nombre;
  uint8_t barras[9];      // 16'  5⅓'  8'  4'  2⅔'  2'  1⅗'  1⅓'  1'   (0..8, como en un Hammond)
  bool lead;              // true = voz solista monofónica en vez de órgano
  bool percusion;         // admite percusión
  float ataque;           // s
};
const float PIE[9] = {0.5f, 1.5f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 8.0f};   // armónico de cada barra
const Registro REG[] = {
  {"ROCK",  {8, 8, 8, 0, 0, 0, 0, 0, 0}, false, true,  0.003f},
  {"LLENO", {8, 8, 8, 8, 6, 4, 0, 0, 0}, false, true,  0.003f},
  {"SUAVE", {8, 8, 6, 0, 0, 0, 0, 0, 0}, false, false, 0.008f},
  {"LEAD",  {0, 0, 0, 0, 0, 0, 0, 0, 0}, true,  false, 0.004f},
};
const int N_REG = sizeof(REG) / sizeof(REG[0]);

// ---- parámetros que mueven los controles (los lee la tarea de audio) ----
volatile float drive = 0.6f, tono = 0.5f, percNivel = 0.6f, clickNivel = 0.3f;
volatile float leslieMezcla = 0.7f, reverbNivel = 0.25f, colaSeg = 0.06f, volumen = 0.8f;
volatile bool  percTercera = true, leslieRapido = false, leslieOn = true;
volatile bool  sostenido = false, panico = false;
volatile int   octava = 0, transp = 0;
volatile int   presetPedido = 0;
int presetActual = -1;
volatile int   vocesSonando = 0;
volatile float cargaCPU = 0;

#define UMBRAL_LIM 0.6f
#define VOLUMEN    0.8f          // el PCM5102 entrega 2,1 Vrms a escala completa: satura amplis chicos
#define TONO_HZ    6500.0f
float limEnv = 0, limGan = 1, limMinBloque = 1, tonoL = 0, tonoR = 0;
volatile float limMin = 1;

float coefTiempo(float t) { return 1.0f - expf(-6.9f / (fmaxf(t, 0.0005f) * SR)); }   // t = s hasta −60 dB

// ============================================================
//  TABLA DE SENO (fase entera de 32 bits: rápida y sin desafinar)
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
static inline float blep(float t, float dt, float inv) {
  if (t < dt) { t *= inv; return t + t - t * t - 1.0f; }
  if (t > 1.0f - dt) { t = (t - 1.0f) * inv; return t * t + t + t + 1.0f; }
  return 0.0f;
}
static inline float sierra(float ph, float dt) { float inv = 1.0f / dt; return 2.0f * ph - 1.0f - blep(ph, dt, inv); }
static inline float saturar(float x) {             // tanh aproximada, llega a ±1 en ±3
  x = fminf(fmaxf(x, -3.0f), 3.0f);
  float x2 = x * x;
  return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// ============================================================
//  VOCES DE ÓRGANO
// ============================================================
struct Voz {
  bool activa; int8_t nota; uint32_t orden; bool pendiente;   // pendiente = soltada con el pedal puesto
  uint8_t nh; uint32_t ph[9], inc[9]; float g[9];            // solo las barras que suenan
  uint32_t phP, incP; float perc;                             // percusión
  float clic, nlp; uint32_t rnd;                              // click de tecla
  float env, nivel; uint8_t et;                               // 0 libre, 1 ataque, 2 sostén, 3 cola
};
Voz voces[NVOCES];
void renderOrgano(Voz &v, float *__restrict M);             // evita el prototipo automático del IDE

float gBarra[9];                                              // nivel de cada barra del registro actual
float cAtaque = 0, cCola = 0;
const float C_PERC = expf(-6.9f / (0.28f * SR));              // percusión «rápida»: 0,28 s hasta −60 dB
const float C_CLIC = expf(-6.9f / (0.006f * SR));
uint32_t contadorOrden = 0, rndFase = 12345;

void prepararRegistro(const Registro &r) {
  float suma2 = 0;
  for (int h = 0; h < 9; h++) {
    gBarra[h] = r.barras[h] ? powf(10.0f, -(8 - r.barras[h]) * 3.0f / 20.0f) : 0;   // 3 dB por paso
    suma2 += gBarra[h] * gBarra[h];
  }
  float norm = suma2 > 0 ? 0.45f / sqrtf(suma2) : 0;
  for (int h = 0; h < 9; h++) gBarra[h] *= norm;
  cAtaque = 1.0f / (r.ataque * SR);
}

void organoOn(int nota) {
  const Registro &r = REG[presetActual];
  int e = -1;
  for (int i = 0; i < NVOCES; i++) if (voces[i].activa && voces[i].nota == nota) { e = i; break; }
  if (e < 0) for (int i = 0; i < NVOCES; i++) if (!voces[i].activa) { e = i; break; }
  if (e < 0) {                                       // robar: la más baja en cola, si no la más vieja
    float min = 2;
    for (int i = 0; i < NVOCES; i++) if (voces[i].et == 3 && voces[i].env < min) { min = voces[i].env; e = i; }
  }
  if (e < 0) {
    uint32_t viejo = UINT32_MAX;
    for (int i = 0; i < NVOCES; i++) if (voces[i].orden < viejo) { viejo = voces[i].orden; e = i; }
  }
  Voz &v = voces[e];
  bool nueva = !v.activa;
  float f = NOTA_BASE_HZ * exp2f(nota / 12.0f);
  v.nh = 0;
  for (int h = 0; h < 9; h++) {
    if (gBarra[h] <= 0) continue;
    float fh = f * PIE[h];
    while (fh > 5800.0f) fh *= 0.5f;                 // como las ruedas fónicas: lo más agudo se repliega
    if (fh < 20.0f) continue;
    v.inc[v.nh] = (uint32_t)(fh * FASE_POR_HZ);
    v.g[v.nh] = gBarra[h];
    if (nueva) { rndFase = rndFase * 1664525u + 1013904223u; v.ph[v.nh] = rndFase; }   // las ruedas giran libres
    v.nh++;
  }
  float fp = f * (percTercera ? 3.0f : 2.0f);
  while (fp > 5800.0f) fp *= 0.5f;
  v.incP = (uint32_t)(fp * FASE_POR_HZ); v.phP = 0;
  v.perc = r.percusion ? percNivel * 0.9f : 0;
  v.clic = clickNivel * 0.5f; v.nlp = 0;
  v.rnd = 0x9E3779B9u * (contadorOrden + 1);
  v.nivel = f > 262.0f ? powf(262.0f / f, 0.3f) : 1.0f;   // los agudos un poco más bajos
  if (nueva) v.env = 0;
  v.et = 1; v.nota = nota; v.activa = true; v.pendiente = false; v.orden = contadorOrden++;
}

void organoOff(int nota) {
  for (int i = 0; i < NVOCES; i++) {
    Voz &v = voces[i];
    if (v.activa && v.nota == nota && v.et != 3) { if (sostenido) v.pendiente = true; else v.et = 3; }
  }
}

void renderOrgano(Voz &v, float *__restrict M) {
  float env = v.env; uint8_t et = v.et;
  const float aInc = cAtaque, rC = cCola, niv = v.nivel;
  const int nh = v.nh;
  float perc = v.perc, clic = v.clic, nlp = v.nlp;
  uint32_t rnd = v.rnd, phP = v.phP; const uint32_t incP = v.incP;
  bool fin = false;
  for (int i = 0; i < BLOQUE; i++) {
    if (et == 1)      { env += aInc; if (env >= 1) { env = 1; et = 2; } }
    else if (et == 3) { env -= env * rC; if (env < 0.0005f) { fin = true; break; } }
    float s = 0;
    for (int h = 0; h < nh; h++) { s += v.g[h] * tabla(v.ph[h]); v.ph[h] += v.inc[h]; }
    if (perc > 0.0003f) { s += perc * tabla(phP); phP += incP; perc *= C_PERC; }
    if (clic > 0.0003f) {                            // click: ruido corto y suavizado (sin chasquido filudo)
      rnd = rnd * 1664525u + 1013904223u;
      nlp += ((int32_t)rnd * 4.6566e-10f - nlp) * 0.35f;
      s += clic * nlp; clic *= C_CLIC;
    }
    M[i] += s * env * niv;
  }
  v.env = env; v.et = et; v.perc = perc; v.clic = clic; v.nlp = nlp; v.rnd = rnd; v.phP = phP;
  if (fin) { v.env = 0; v.et = 0; v.activa = false; }
}

void soltarOrgano() {
  for (int i = 0; i < NVOCES; i++) if (voces[i].activa) { voces[i].et = 3; voces[i].pendiente = false; }
}

// ============================================================
//  VOZ SOLISTA (LEAD): dos sierras levemente desafinadas, monofónica, con glissando
//  entre notas ligadas y vibrato que aparece de a poco en las notas largas
// ============================================================
struct Lead { bool activa; uint8_t et; float dt, dtObj, ph1, ph2, env, vibPh, vibEnv; } lead;
void renderLead(float *__restrict M);
const float C_GLIDE   = 1.0f - expf(-1.0f / (0.025f * SR));
const float C_VIBENV  = 1.0f - expf(-1.0f / (0.6f * SR));
const float C_DECLEAD = 1.0f - expf(-1.0f / (1.5f * SR));

void leadOn(int nota, bool ligado) {
  float f = NOTA_BASE_HZ * exp2f(nota / 12.0f);
  lead.dtObj = f / SR;
  if (!ligado || !lead.activa) {
    lead.dt = lead.dtObj; lead.et = 1; lead.vibEnv = 0;
    if (!lead.activa) { lead.env = 0; lead.ph1 = 0; lead.ph2 = 0.5f; }
  }
  lead.activa = true;
}
void leadOff() { if (lead.activa) lead.et = 3; }

void renderLead(float *__restrict M) {
  float dt = lead.dt, ph1 = lead.ph1, ph2 = lead.ph2, env = lead.env, vibPh = lead.vibPh, vibEnv = lead.vibEnv;
  uint8_t et = lead.et; const float dtObj = lead.dtObj, aInc = cAtaque, rC = cCola;
  bool fin = false;
  for (int i = 0; i < BLOQUE; i++) {
    if (et == 1)      { env += aInc; if (env >= 1) { env = 1; et = 2; } }
    else if (et == 2) { env += (0.7f - env) * C_DECLEAD; }
    else if (et == 3) { env -= env * rC; if (env < 0.0005f) { fin = true; break; } }
    dt += (dtObj - dt) * C_GLIDE;
    vibEnv += (1.0f - vibEnv) * C_VIBENV;
    float vm = 1.0f + 0.0087f * vibEnv * seno(vibPh);   // ±15 cents a 5,5 Hz
    vibPh += 5.5f / SR; if (vibPh >= 1) vibPh -= 1;
    float d1 = dt * vm * 1.0029f, d2 = dt * vm * 0.9971f;   // ±5 cents
    float o = sierra(ph1, d1) + sierra(ph2, d2);
    ph1 += d1; if (ph1 >= 1) ph1 -= 1;
    ph2 += d2; if (ph2 >= 1) ph2 -= 1;
    M[i] += 0.3f * o * env;
  }
  lead.dt = dt; lead.ph1 = ph1; lead.ph2 = ph2; lead.env = env; lead.vibPh = vibPh; lead.vibEnv = vibEnv; lead.et = et;
  if (fin) { lead.activa = false; lead.env = 0; lead.et = 0; }
}

// ============================================================
//  LESLIE Y REVERB
// ============================================================
#define LLES 256
float bufLes[LLES]; int posLes = 0;
static inline float leerLes(float d) {
  float rp = posLes - d; if (rp < 0) rp += LLES;
  int i0 = (int)rp; float fr = rp - i0; int i1 = (i0 + 1) & (LLES - 1);
  return bufLes[i0] + fr * (bufLes[i1] - bufLes[i0]);
}

const int LARGO_REV[4] = {1117, 1361, 1559, 1801};
float lineaRev[4][1801]; int posRev[4]; float lpRev[4];
float ap1[225], ap2[556]; int pa1 = 0, pa2 = 0;
static inline float allpass(float x, float *buf, int len, int &pos) {
  float b = buf[pos]; float y = -0.6f * x + b;
  buf[pos] = x + 0.6f * y; if (++pos >= len) pos = 0;
  return y;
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
  static float M[BLOQUE];
  static int16_t salida[BLOQUE * 2];
  uint64_t antes = 0;
  bool sostAntes = false;
  int octAntes = 0, trAntes = 0;
  int8_t pila[N_TECLAS]; int nPila = 0; int teclaLead = -1;   // teclas apretadas, en orden (para el LEAD)
  float hornHz = 0.8f, drumHz = 0.67f, hornPh = 0, drumPh = 0.3f, mezLes = 0, colaUsada = -1;
  float hpZ = 0, dcX = 0, dcY = 0, cab1 = 0, cab2 = 0, cruce = 0;
  const float ciclosBloque = (float)BLOQUE / SR * getCpuFrequencyMhz() * 1e6f;
  // el motor del Leslie: la bocina acelera en ~0,7 s, el tambor (más pesado) en ~3 s
  const float K_HORN_SUBE = 1.0f - expf(-(float)BLOQUE / (0.7f * SR)), K_HORN_BAJA = 1.0f - expf(-(float)BLOQUE / (1.0f * SR));
  const float K_DRUM_SUBE = 1.0f - expf(-(float)BLOQUE / (3.0f * SR)), K_DRUM_BAJA = 1.0f - expf(-(float)BLOQUE / (4.5f * SR));
  const float C_HP = 1.0f - expf(-2.0f * PI * 70.0f / SR);
  const float C_CRUCE = 1.0f - expf(-2.0f * PI * 800.0f / SR);
  const float C_TONO = 1.0f - expf(-2.0f * PI * TONO_HZ / SR);
  const float D0 = 66.0f, DM = 19.0f;               // retardo de la bocina en muestras (efecto Doppler ±1,8 %)

  for (;;) {
    uint32_t t0 = ESP.getCycleCount();

    int pp = presetPedido;
    if (pp != presetActual) {                        // cambio de sonido: corta todo
      presetActual = pp; prepararRegistro(REG[pp]);
      for (int i = 0; i < NVOCES; i++) { voces[i].activa = false; voces[i].et = 0; }
      lead.activa = false; nPila = 0; teclaLead = -1; antes = 0;
    }
    const Registro &rg = REG[presetActual];
    float cs = colaSeg;
    if (cs != colaUsada) { colaUsada = cs; cCola = coefTiempo(cs); }

    if (panico) {
      for (int i = 0; i < NVOCES; i++) { voces[i].activa = false; voces[i].et = 0; }
      lead.activa = false; nPila = 0; teclaLead = -1;
      memset(lineaRev, 0, sizeof(lineaRev)); memset(lpRev, 0, sizeof(lpRev));
      memset(ap1, 0, sizeof(ap1)); memset(ap2, 0, sizeof(ap2)); memset(bufLes, 0, sizeof(bufLes));
      antes = 0; panico = false;
    }

    uint64_t ahora = tomarTeclas();
    bool sost = sostenido;
    int oc = octava, tr = transp;
    if (oc != octAntes || tr != trAntes) {           // cambio de octava o tono: suelta lo que suena
      soltarOrgano(); leadOff(); nPila = 0; teclaLead = -1; antes = 0; octAntes = oc; trAntes = tr;
    }
    const int desp = 12 * oc + tr;

    uint64_t cambios = ahora ^ antes;
    if (!rg.lead) {
      while (cambios) {
        int n = __builtin_ctzll(cambios); cambios &= cambios - 1;
        if (ahora & (1ULL << n)) organoOn(n + desp); else organoOff(n + desp);
      }
    } else {                                          // monofónico: manda la última tecla apretada
      while (cambios) {
        int n = __builtin_ctzll(cambios); cambios &= cambios - 1;
        int k = 0; for (int i = 0; i < nPila; i++) if (pila[i] != n) pila[k++] = pila[i];
        nPila = k;
        if (ahora & (1ULL << n)) pila[nPila++] = n;
      }
      int obj = nPila ? pila[nPila - 1] : -1;
      if (obj != teclaLead) {
        if (obj >= 0) leadOn(obj + desp, teclaLead >= 0);   // ligado si venías de otra tecla apretada
        else if (!sost) leadOff();
        teclaLead = obj;
      }
    }
    antes = ahora;

    if (sostAntes && !sost) {                         // se soltó el pedal
      for (int i = 0; i < NVOCES; i++)
        if (voces[i].activa && voces[i].pendiente) { voces[i].et = 3; voces[i].pendiente = false; }
      if (rg.lead && nPila == 0) leadOff();
    }
    sostAntes = sost;

    // ---- voces ----
    memset(M, 0, sizeof(M));
    int sonando = 0;
    for (int i = 0; i < NVOCES; i++) if (voces[i].activa) { renderOrgano(voces[i], M); sonando++; }
    if (lead.activa) { renderLead(M); sonando++; }
    vocesSonando = sonando;

    // ---- parámetros del bloque ----
    const float u = drive;
    const float G = 1.0f + 30.0f * u * u;              // ganancia del «amplificador»
    const float comp = powf(G, -0.36f);                // compensa el volumen al saturar
    const float sesgo = 0.12f * u, satSesgo = saturar(sesgo);   // asimetría de válvula
    const float fCab = 1200.0f * powf(7000.0f / 1200.0f, tono);
    const float cCab = 1.0f - expf(-2.0f * PI * fCab / SR);
    const bool rapido = leslieRapido;
    float hObj = rapido ? 6.7f : 0.8f, dObj = rapido ? 5.9f : 0.67f;
    hornHz += (hObj - hornHz) * (hObj > hornHz ? K_HORN_SUBE : K_HORN_BAJA);
    drumHz += (dObj - drumHz) * (dObj > drumHz ? K_DRUM_SUBE : K_DRUM_BAJA);
    const float hornInc = hornHz / SR, drumInc = drumHz / SR;
    const float mezObj = leslieOn ? leslieMezcla : 0.0f;
    const float humedo = reverbNivel * 0.5f;
    const float volFinal = 30000 * VOLUMEN * volumen;

    for (int i = 0; i < BLOQUE; i++) {
      // amplificador: pasa-altos, saturación asimétrica, sin continua, y caja (2 pasa-bajos)
      float x = M[i] * 0.5f;
      hpZ += (x - hpZ) * C_HP; x -= hpZ;
      float y = (saturar(G * x + sesgo) - satSesgo) * comp;
      float yd = y - dcX + 0.995f * dcY; dcX = y; dcY = yd;
      cab1 += (yd - cab1) * cCab; cab2 += (cab1 - cab2) * cCab;
      x = cab2;

      // Leslie: bocina (agudos, con Doppler y volumen que gira) + tambor (graves, solo volumen)
      cruce += (x - cruce) * C_CRUCE;
      float bajo = cruce, alto = x - cruce;
      bufLes[posLes] = alto;
      float sa = seno(hornPh), ca = seno(hornPh + 0.25f), cb = seno(drumPh + 0.25f);
      float hL = leerLes(D0 + DM * sa) * (0.7f + 0.3f * ca);
      float hR = leerLes(D0 - DM * sa) * (0.7f - 0.3f * ca);
      float dL = bajo * (0.82f + 0.18f * cb), dR = bajo * (0.82f - 0.18f * cb);
      posLes = (posLes + 1) & (LLES - 1);
      hornPh += hornInc; if (hornPh >= 1) hornPh -= 1;
      drumPh += drumInc; if (drumPh >= 1) drumPh -= 1;
      mezLes += (mezObj - mezLes) * 0.0005f;
      float l = x + mezLes * ((hL + dL) * 1.25f - x);
      float r = x + mezLes * ((hR + dR) * 1.25f - x);

      // reverb corta: 2 allpass + red de 4 retardos (Hadamard)
      float xr = allpass(allpass((l + r) * 0.5f + 1e-18f, ap1, 225, pa1), ap2, 556, pa2);
      float o[4];
      for (int q = 0; q < 4; q++) { o[q] = lineaRev[q][posRev[q]]; lpRev[q] += (o[q] - lpRev[q]) * 0.55f; }
      float a = lpRev[0], b = lpRev[1], c = lpRev[2], d = lpRev[3];
      float h[4] = {(a + b + c + d) * 0.5f, (a - b + c - d) * 0.5f, (a + b - c - d) * 0.5f, (a - b - c + d) * 0.5f};
      for (int q = 0; q < 4; q++) {
        lineaRev[q][posRev[q]] = xr + 0.84f * h[q];
        if (++posRev[q] >= LARGO_REV[q]) posRev[q] = 0;
      }
      l += humedo * (o[0] + o[2]);
      r += humedo * (o[1] + o[3]);

      // limitador (baja el volumen en vez de distorsionar el parlante)
      float pico = fmaxf(fabsf(l), fabsf(r));
      if (pico > limEnv) limEnv = pico; else limEnv += (pico - limEnv) * 0.00008f;
      float objetivo = limEnv > UMBRAL_LIM ? UMBRAL_LIM / limEnv : 1.0f;
      limGan += (objetivo - limGan) * (objetivo < limGan ? 0.03f : 0.00015f);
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

// nota 0 = Do3 (la tecla más grave sin transponer)
void nombreNota(int nota, char *s, size_t len) {
  static const char *NOM[12] = {"Do","Do#","Re","Re#","Mi","Fa","Fa#","Sol","Sol#","La","La#","Si"};
  int o = nota >= 0 ? nota / 12 : -((11 - nota) / 12);
  snprintf(s, len, "%s%d", NOM[nota - 12 * o], 3 + o);
}

// ============================================================
//  GUÍA
// ============================================================
#define MAX_GUIA 800
int16_t GUIA[MAX_GUIA]; int guiaLargo = 0, guiaPos = 0, guiaError = -1000;
bool guiaActiva = false;

int leerNota(const char *t) {                       // devuelve la nota (0 = Do3) o −1000 si no se entiende
  char s[12]; int n = 0;
  for (; t[n] && n < 11; n++) s[n] = tolower((unsigned char)t[n]);
  s[n] = 0;
  static const char *NOMBRES[14] = {"sol","do","re","mi","fa","la","si","c","d","e","f","g","a","b"};
  static const int8_t SEMI[14]   = {7, 0, 2, 4, 5, 9, 11, 0, 2, 4, 5, 7, 9, 11};
  int semi = -100; const char *q = s;
  for (int i = 0; i < 14; i++) {
    size_t L = strlen(NOMBRES[i]);
    if (strncmp(s, NOMBRES[i], L) == 0) { semi = SEMI[i]; q = s + L; break; }
  }
  if (semi == -100) return -1000;
  while (*q == '#' || *q == 'b') { semi += (*q == '#') ? 1 : -1; q++; }
  if (!isdigit((unsigned char)*q)) return -1000;
  for (const char *r = q; *r; r++) if (!isdigit((unsigned char)*r)) return -1000;
  return (atoi(q) - 3) * 12 + semi;
}

void cargarGuia() {
  const char *p = GUIA_TEXTO;
  char tok[16];
  guiaLargo = 0;
  while (*p && guiaLargo < MAX_GUIA) {
    while (*p && strchr(" \t\r\n,|", *p)) p++;
    int n = 0;
    while (*p && !strchr(" \t\r\n,|", *p)) { if (n < 15) tok[n++] = *p; p++; }
    tok[n] = 0;
    if (!n) continue;
    int nota = leerNota(tok);
    if (nota == -1000) Serial.printf("Guía: no entiendo «%s», la salto\n", tok);
    else GUIA[guiaLargo++] = nota;
  }
  Serial.printf("Guía: %d notas cargadas\n", guiaLargo);
}

// ============================================================
//  PLACA CONTROL
// ============================================================
char aviso[20] = ""; uint32_t tAviso = 0;
void avisar(const char *fmt, ...) {
  va_list ap; va_start(ap, fmt); vsnprintf(aviso, sizeof(aviso), fmt, ap); va_end(ap);
  tAviso = millis();
  Serial.printf("> %s\n", aviso);
}

void aplicarPot(int c, float u, bool mostrar) {          // u = 0..1
  switch (c) {
    case 0: drive = u; if (mostrar) avisar("DRIVE %d%%", (int)(u * 100)); break;
    case 1: tono = u; if (mostrar) avisar("TONO %dHz", (int)(1200.0f * powf(7000.0f / 1200.0f, u))); break;
    case 2: percNivel = u < 0.03f ? 0 : u;
            if (mostrar) { if (percNivel > 0) avisar("PERC %d%%", (int)(u * 100)); else avisar("PERC NO"); } break;
    case 3: clickNivel = u < 0.03f ? 0 : u; if (mostrar) avisar("CLICK %d%%", (int)(clickNivel * 100)); break;
    case 4: leslieMezcla = u; if (mostrar) avisar("LESLIE %d%%", (int)(u * 100)); break;
    case 5: reverbNivel = u; if (mostrar) avisar("REVERB %d%%", (int)(u * 100)); break;
    case 6: colaSeg = 0.01f * powf(100.0f, u); if (mostrar) avisar("COLA %dms", (int)(colaSeg * 1000)); break;
    case 7: volumen = u < 0.02f ? 0 : powf(10.0f, (u - 1) * 2); if (mostrar) avisar("VOLUMEN %d%%", (int)(u * 100)); break;
  }
}

void cambiarLeslie() { leslieRapido = !leslieRapido; avisar(leslieRapido ? "LESLIE RAPIDO" : "LESLIE LENTO"); }
void cambiarTransp(int t) { transp = t < -12 ? -12 : (t > 12 ? 12 : t); avisar("TRANSP %+d", (int)transp); }

void apretarSwitch(int s) {                                // s = 1..16
  if (s <= N_REG) { presetPedido = s - 1; avisar("%s", REG[s - 1].nombre); return; }
  switch (s) {
    case 5:  percTercera = !percTercera; avisar(percTercera ? "PERC 3a" : "PERC 2a"); break;
    case 6:  cambiarLeslie(); break;
    case 7:  leslieOn = !leslieOn; avisar(leslieOn ? "LESLIE SI" : "LESLIE NO"); break;
    case 8:
      if (!guiaLargo) { avisar("GUIA VACIA"); break; }
      guiaActiva = !guiaActiva; guiaError = -1000; avisar(guiaActiva ? "GUIA SI" : "GUIA NO"); break;
    case 9:  sostenido = !sostenido; avisar("SOST %s", sostenido ? "SI" : "NO"); break;
    case 10: if (octava > -2) octava = octava - 1; avisar("OCTAVA %+d", (int)octava); break;
    case 11: if (octava < 2) octava = octava + 1; avisar("OCTAVA %+d", (int)octava); break;
    case 12: guiaPos = 0; guiaError = -1000; avisar("GUIA INICIO"); break;
    case 13: if (guiaPos > 0) guiaPos--; guiaError = -1000; avisar("GUIA %d/%d", guiaPos + 1, guiaLargo); break;
    case 14: cambiarTransp(0); break;
    case 16: sostenido = false; panico = true; avisar("SILENCIO"); break;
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
  char s[10];
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);

  if (guiaActiva) {
    oled.setTextSize(1); oled.setCursor(0, 0);
    oled.printf("GUIA %d/%d", guiaPos + 1, guiaLargo);
    oled.setCursor(92, 0); oled.printf("%s", REG[presetPedido].nombre);
    nombreNota(GUIA[guiaPos], s, sizeof(s));
    oled.setTextSize(3);
    oled.setCursor((128 - (int)strlen(s) * 18) / 2, 14); oled.print(s);
    oled.setTextSize(1); oled.setCursor(0, 44); oled.print("luego:");
    for (int k = 1; k <= 2 && guiaPos + k < guiaLargo; k++) {
      nombreNota(GUIA[guiaPos + k], s, sizeof(s)); oled.printf(" %s", s);
    }
    oled.setCursor(0, 55);
    if (guiaError != -1000) { nombreNota(guiaError, s, sizeof(s)); oled.printf("tocaste %s", s); }
    else if (octava || transp) oled.printf("oct %+d  transp %+d", (int)octava, (int)transp);
  } else {
    oled.setTextSize(2); oled.setCursor(0, 0);
    oled.print(REG[presetPedido].nombre);
    oled.setTextSize(1);
    oled.setCursor(104, 0); oled.printf("%d/%d", presetPedido + 1, N_REG);

    oled.setCursor(0, 22); oled.printf("DRIVE %d%%", (int)(drive * 100));
    oled.setCursor(72, 22);
    oled.print(!leslieOn ? "LESLIE NO" : (leslieRapido ? "RAPIDO" : "LENTO"));
    oled.setCursor(0, 33); oled.printf("OCT %+d  TRANSP %+d", (int)octava, (int)transp);
    oled.setCursor(0, 44);
    if (REG[presetPedido].percusion && percNivel > 0) oled.printf("PERC %s", percTercera ? "3a" : "2a");
    else oled.print("PERC --");
    if (!hayMcp) { oled.setCursor(0, 53); oled.print("TECLADO NO RESPONDE"); }
    else {
      if (sostenido) { oled.fillRect(0, 53, 29, 11, SSD1306_WHITE); oled.setTextColor(SSD1306_BLACK); }
      oled.setCursor(3, 55); oled.print("SOST");
      oled.setTextColor(SSD1306_WHITE);
      oled.setCursor(72, 55); oled.printf("CPU %2d%%", (int)(cargaCPU * 100));
    }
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
  Serial.println("\n=== ORGANO ROCK CEREBRO ===");

  for (int i = 0; i <= TAB; i++) SENO[i] = sinf(2 * PI * i / TAB);
  cargarGuia();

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
  Serial.println("B1 = sonido · B2 = Leslie lento/rapido · encoder = transponer · pulsador = sostenido");
  Serial.println("Control: P1 drive · P2 tono · P3 percusion · P4 click · P5 leslie · P6 reverb · P7 cola · P8 volumen");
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

    if (guiaActiva && nuevas) {                     // guía: ¿tocaste la nota que tocaba?
      for (int n = 0; n < N_TECLAS; n++) {
        if (!(nuevas & (1ULL << n))) continue;
        int nota = n + 12 * octava + transp;
        if (nota == GUIA[guiaPos]) {
          guiaError = -1000;
          if (++guiaPos >= guiaLargo) { guiaPos = 0; avisar("FIN! OTRA VEZ"); }
        } else guiaError = nota;
      }
      sucio = true;
    }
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
    if (b1 && !b1Ant) { presetPedido = (presetPedido + 1) % N_REG; avisar("%s", REG[presetPedido].nombre); sucio = true; tBoton = millis(); }
    if (b2 && !b2Ant) { cambiarLeslie(); sucio = true; tBoton = millis(); }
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

  // ---- pantalla: solo cuando cambia algo (nunca por tocar notas fuera de la guía) ----
  if (sucio && millis() - tOled > 120) { tOled = millis(); sucio = false; dibujar(); }

  if (millis() - tLog > 2000) {
    tLog = millis();
    float lm = limMin; limMin = 1;
    Serial.printf("[%s] drive %d%% | leslie %s | voces %d  CPU audio %d%% | limitador %.1f dB\n",
                  REG[presetPedido].nombre, (int)(drive * 100), leslieOn ? (leslieRapido ? "rapido" : "lento") : "no",
                  (int)vocesSonando, (int)(cargaCPU * 100), 20 * log10f(lm));
  }
}
