#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <math.h>

PSP_MODULE_INFO("MiBarrio", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define CELDA 8.0f
#define ANCHO 16
#define ALTO  12

/* Editá este mapa: . calle   P plaza   1-6 edificio (número = altura) */
static const char *mapa[ALTO] = {
    "3345..2233..4455",
    "3..5..2..3..4..5",
    "................",
    "................",
    "22..PPPP..66..33",
    "24..PPPP..65..31",
    "................",
    "................",
    "11..3344..22..55",
    "12..3..4..2...54",
    "................",
    "4433..1122..3366",
};

typedef struct { float u, v, nx, ny, nz, x, y, z; } Vertice;

static unsigned int __attribute__((aligned(16))) lista[65536];
static Vertice __attribute__((aligned(16))) cubo[30];   /* 5 caras */
static Vertice __attribute__((aligned(16))) suelo[6];

static unsigned int __attribute__((aligned(16))) tex[3][64 * 64]; /* pared, asfalto, vereda */
typedef struct { float x, z, dx, dz; int vida; } Bala;
static Bala balas[16];
static float blancos[6][2] = {{68,20},{20,52},{100,52},{68,84},{36,20},{116,84}};
static int caido[6];

static void crear_texturas(void)
{
    int x, y;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            int ruido = ((x * 37 + y * 91 + x * y * 7) % 23);
            int i = y * 64 + x;
            /* pared de ladrillo con dos ventanas por piso */
            int junta = (y % 8 == 0) || ((x + (y / 8 % 2) * 8) % 16 == 0);
            unsigned int c = junta ? 0xffb0b0b0 : 0xffd8d8d8 - ruido * 0x010101;
            int wx = x % 32;
            if (wx >= 7 && wx < 25 && y >= 14 && y < 50) {
                if (wx < 9 || wx >= 23 || y < 16 || y >= 48 || wx == 16) c = 0xffeeeeee;
                else c = 0xff503828 + (y < 30 ? 0x302820 : 0);   /* vidrio */
            }
            tex[0][i] = c;
            tex[1][i] = 0xff606060 - ruido * 0x010101;
            if (x >= 30 && x < 34 && y < 32) tex[1][i] = 0xff30c0e0;   /* línea amarilla */
            tex[2][i] = (x % 16 == 0 || y % 16 == 0) ? 0xff808080 : 0xffb0b0b0 - ruido * 0x010101;
        }
}

/* Genera el cubo una sola vez; después se reutiliza muchas veces */
static void crear_modelos(void)
{
    static const float caras[5][4][3] = {
        {{1,0,0},{1,1,0},{1,1,1},{1,0,1}},
        {{0,0,1},{0,1,1},{0,1,0},{0,0,0}},
        {{0,0,1},{1,0,1},{1,1,1},{0,1,1}},
        {{1,0,0},{0,0,0},{0,1,0},{1,1,0}},
        {{0,1,0},{0,1,1},{1,1,1},{1,1,0}},
    };
    static const float normales[5][3] = {{1,0,0},{-1,0,0},{0,0,1},{0,0,-1},{0,1,0}};
    static const int orden[6] = {0,1,2,0,2,3};
    int c, i;

    for (c = 0; c < 5; c++)
        for (i = 0; i < 6; i++) {
            const float *p = caras[c][orden[i]];
            float u = c < 2 ? p[2] : p[0];
            float w = c < 4 ? 1.0f - p[1] : p[2];
            Vertice v = { u, w, normales[c][0], normales[c][1], normales[c][2],
                          p[0] - 0.5f, p[1], p[2] - 0.5f };
            cubo[c * 6 + i] = v;
        }
    for (i = 0; i < 6; i++) {          /* la tapa del cubo, a nivel del piso */
        suelo[i] = cubo[24 + i];
        suelo[i].y = 0.0f;
    }
    sceKernelDcacheWritebackAll();
}

static void dibujar(const Vertice *malla, int n, float x, float z,
                    float sx, float sy, float sz, unsigned int color)
{
    ScePspFVector3 pos = { x, 0.0f, z };
    ScePspFVector3 esc = { sx, sy, sz };

    sceGumLoadIdentity();
    sceGumTranslate(&pos);
    sceGumScale(&esc);
    sceGuColor(color);                 /* formato 0xAABBGGRR */
    sceGumDrawArray(GU_TRIANGLES,
        GU_TEXTURE_32BITF | GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_3D, n, 0, malla);
}

/* caja relativa a la matriz actual; rot la balancea desde arriba */
static void parte(float x, float y, float z, float sx, float sy, float sz,
                  float rot, unsigned int color)
{
    ScePspFVector3 pos = { x, y + sy, z }, baja = { 0, -sy, 0 }, esc = { sx, sy, sz };
    sceGumPushMatrix();
    sceGumTranslate(&pos);
    sceGumRotateX(rot);
    sceGumTranslate(&baja);
    sceGumScale(&esc);
    sceGuColor(color);
    sceGumDrawArray(GU_TRIANGLES,
        GU_TEXTURE_32BITF | GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 30, 0, cubo);
    sceGumPopMatrix();
}

static void textura(int t)
{
    sceGuTexImage(0, 64, 64, 64, tex[t]);
}

static char celda_en(float x, float z)
{
    int i = (int)floorf(x / CELDA), j = (int)floorf(z / CELDA);
    if (i < 0 || j < 0 || i >= ANCHO || j >= ALTO) return '#';
    return mapa[j][i];
}

static int libre(float x, float z)
{
    const float r = 0.8f;              /* radio del jugador */
    int a, b;
    for (a = -1; a <= 1; a += 2)
        for (b = -1; b <= 1; b += 2) {
            char c = celda_en(x + a * r, z + b * r);
            if (c != '.' && c != 'P') return 0;
        }
    return 1;
}

static int salir_cb(int a, int b, void *c) { sceKernelExitGame(); return 0; }

static int hilo_cb(SceSize args, void *argp)
{
    int id = sceKernelCreateCallback("salir", salir_cb, NULL);
    sceKernelRegisterExitCallback(id);
    sceKernelSleepThreadCB();
    return 0;
}

static void iniciar_graficos(void)
{
    sceGuInit();
    sceGuStart(GU_DIRECT, lista);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, 512);
    sceGuDispBuffer(480, 272, (void *)0x88000, 512);
    sceGuDepthBuffer((void *)0x110000, 512);
    sceGuOffset(2048 - 240, 2048 - 136);
    sceGuViewport(2048, 2048, 480, 272);
    sceGuDepthRange(65535, 0);
    sceGuScissor(0, 0, 480, 272);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDepthFunc(GU_GEQUAL);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuEnable(GU_CLIP_PLANES);
    sceGuDisable(GU_CULL_FACE);
    sceGuShadeModel(GU_SMOOTH);
    sceGuEnable(GU_LIGHTING);
    sceGuEnable(GU_LIGHT0);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

int main(void)
{
    float x = 8 * CELDA, z = 7 * CELDA, giro = 0.0f;
    const unsigned int niebla = 0xff908880;
    SceCtrlData pad;
    int hilo = sceKernelCreateThread("cb", hilo_cb, 0x11, 0xFA0, 0, 0);
    if (hilo >= 0) sceKernelStartThread(hilo, 0, 0);

    float paso = 0;
    int espera = 0;
    crear_texturas();
    crear_modelos();
    iniciar_graficos();
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    for (;;) {
        sceCtrlReadBufferPositive(&pad, 1);
        float avance = (128 - pad.Ly) / 128.0f;
        float lado = (pad.Lx - 128) / 128.0f;
        if (fabsf(avance) < 0.25f) avance = 0;    /* zona muerta */
        if (fabsf(lado) < 0.25f) lado = 0;
        if (pad.Buttons & PSP_CTRL_UP) avance = 1;
        if (pad.Buttons & PSP_CTRL_DOWN) avance = -1;
        if (pad.Buttons & PSP_CTRL_LEFT) lado = -1;
        if (pad.Buttons & PSP_CTRL_RIGHT) lado = 1;

        giro -= lado * 0.05f;
        float fx = -sinf(giro), fz = -cosf(giro);
        float nx = x + fx * avance * 0.4f, nz = z + fz * avance * 0.4f;
        if (libre(nx, z)) x = nx;
        if (libre(x, nz)) z = nz;

        if (avance != 0) paso += 0.25f; else paso = 0;

        /* disparo con el gatillo R */
        if (espera > 0) espera--;
        if ((pad.Buttons & PSP_CTRL_RTRIGGER) && espera == 0)
            for (int k = 0; k < 16; k++)
                if (balas[k].vida == 0) {
                    Bala b = { x + fx - fz * 0.45f, z + fz + fx * 0.45f, fx, fz, 50 };
                    balas[k] = b;
                    espera = 8;
                    break;
                }
        for (int k = 0; k < 16; k++) {
            Bala *b = &balas[k];
            if (b->vida == 0) continue;
            b->x += b->dx; b->z += b->dz; b->vida--;
            char c = celda_en(b->x, b->z);
            if (c != '.' && c != 'P') b->vida = 0;
            for (int t = 0; t < 6; t++)
                if (!caido[t] && fabsf(b->x - blancos[t][0]) < 1.0f
                              && fabsf(b->z - blancos[t][1]) < 1.0f) {
                    caido[t] = 300;
                    b->vida = 0;
                }
        }
        for (int t = 0; t < 6; t++) if (caido[t] > 0) caido[t]--;

        sceGuStart(GU_DIRECT, lista);
        sceGuClearColor(niebla);
        sceGuClearDepth(0);
        sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

        sceGumMatrixMode(GU_PROJECTION);
        sceGumLoadIdentity();
        sceGumPerspective(65.0f, 16.0f / 9.0f, 0.5f, 120.0f);

        sceGumMatrixMode(GU_VIEW);
        sceGumLoadIdentity();
        float dist = 6.0f;
        while (dist > 0.5f && !libre(x - fx * dist, z - fz * dist)) dist -= 0.25f;
        sceGumRotateX(0.22f);
        sceGumRotateY(-giro);
        ScePspFVector3 ojo = { -(x - fx * dist), -3.8f, -(z - fz * dist) };
        sceGumTranslate(&ojo);
        sceGumMatrixMode(GU_MODEL);

        ScePspFVector3 sol = { 0.4f, 0.8f, 0.3f };
        sceGuLight(0, GU_DIRECTIONAL, GU_DIFFUSE, &sol);
        sceGuLightColor(0, GU_DIFFUSE, 0xffa0c8e0);
        sceGuAmbient(0xff606060);
        sceGuFog(30.0f, 80.0f, niebla);
        sceGuEnable(GU_FOG);

        sceGuEnable(GU_TEXTURE_2D);
        sceGuTexMode(GU_PSM_8888, 0, 0, 0);
        sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGB);
        sceGuTexFilter(GU_LINEAR, GU_LINEAR);
        sceGuTexWrap(GU_REPEAT, GU_REPEAT);

        for (int j = 0; j < ALTO; j++)
            for (int i = 0; i < ANCHO; i++) {
                float cx = (i + 0.5f) * CELDA, cz = (j + 0.5f) * CELDA;
                float dx = cx - x, dz = cz - z;
                /* no dibujar lo lejano ni lo que quedó atrás */
                if (dx * dx + dz * dz > 80.0f * 80.0f) continue;
                if (dx * fx + dz * fz < -CELDA * 1.5f) continue;

                char c = mapa[j][i];
                textura(c == '.' ? 1 : 2);
                sceGuTexScale(1, 1);
                dibujar(suelo, 6, cx, cz, CELDA, 1, CELDA,
                        c == 'P' ? 0xff60c080 : 0xffd0d0d0);
                if (c >= '1' && c <= '6') {
                    unsigned int color = ((i + j) % 3 == 0) ? 0xff607cc0 :
                                         ((i + j) % 3 == 1) ? 0xffc8d0d8 : 0xffa0b8c0;
                    float h = (c - '0') * 4.0f;
                    textura(0);
                    sceGuTexScale(2, c - '0');
                    dibujar(cubo, 24, cx, cz, CELDA * 0.9f, h, CELDA * 0.9f, color);
                    textura(2);
                    sceGuTexScale(2, 2);
                    dibujar(cubo + 24, 6, cx, cz, CELDA * 0.9f, h, CELDA * 0.9f, 0xff606870);
                }
            }

        sceGuDisable(GU_TEXTURE_2D);

        for (int t = 0; t < 6; t++)          /* blancos */
            if (!caido[t])
                dibujar(cubo, 30, blancos[t][0], blancos[t][1], 1, 2, 1, 0xff2020e0);

        for (int k = 0; k < 16; k++)         /* balas */
            if (balas[k].vida) {
                ScePspFVector3 p = { balas[k].x, 1.5f, balas[k].z }, e = { 0.2f, 0.2f, 0.2f };
                sceGumLoadIdentity();
                sceGumTranslate(&p);
                sceGumScale(&e);
                sceGuColor(0xff00ffff);
                sceGumDrawArray(GU_TRIANGLES, GU_TEXTURE_32BITF | GU_NORMAL_32BITF |
                    GU_VERTEX_32BITF | GU_TRANSFORM_3D, 30, 0, cubo);
            }

        /* personaje */
        ScePspFVector3 yo = { x, 0, z };
        sceGumLoadIdentity();
        sceGumTranslate(&yo);
        sceGumRotateY(giro);
        float s = sinf(paso) * 0.6f;
        parte(-0.2f, 0.0f, 0, 0.3f, 0.9f, 0.3f,  s, 0xff704030);    /* piernas */
        parte( 0.2f, 0.0f, 0, 0.3f, 0.9f, 0.3f, -s, 0xff704030);
        parte( 0.0f, 0.9f, 0, 0.8f, 0.8f, 0.4f,  0, 0xff303840);    /* torso */
        parte( 0.0f, 1.72f, 0, 0.42f, 0.42f, 0.42f, 0, 0xff80a8e0); /* cabeza */
        parte(-0.52f, 0.9f, 0, 0.2f, 0.8f, 0.22f, -s, 0xff303840);  /* brazo */
        parte( 0.52f, 0.9f, 0, 0.2f, 0.8f, 0.22f, 1.57f, 0xff303840); /* brazo armado */
        parte( 0.52f, 1.45f, -0.9f, 0.12f, 0.16f, 0.5f, 0, 0xff101010); /* arma */

        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }
    return 0;
}
