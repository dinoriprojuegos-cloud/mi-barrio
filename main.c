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

typedef struct { float nx, ny, nz, x, y, z; } Vertice;

static unsigned int __attribute__((aligned(16))) lista[65536];
static Vertice __attribute__((aligned(16))) cubo[30];   /* 5 caras */
static Vertice __attribute__((aligned(16))) suelo[6];

/* Genera el cubo una sola vez; después se reutiliza muchas veces */
static void crear_modelos(void)
{
    static const float caras[5][4][3] = {
        {{1,0,0},{1,1,0},{1,1,1},{1,0,1}},
        {{0,0,1},{0,1,1},{0,1,0},{0,0,0}},
        {{0,1,0},{0,1,1},{1,1,1},{1,1,0}},
        {{0,0,1},{1,0,1},{1,1,1},{0,1,1}},
        {{1,0,0},{0,0,0},{0,1,0},{1,1,0}},
    };
    static const float normales[5][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,0,1},{0,0,-1}};
    static const int orden[6] = {0,1,2,0,2,3};
    int c, i;

    for (c = 0; c < 5; c++)
        for (i = 0; i < 6; i++) {
            const float *p = caras[c][orden[i]];
            Vertice v = { normales[c][0], normales[c][1], normales[c][2],
                          p[0] - 0.5f, p[1], p[2] - 0.5f };
            cubo[c * 6 + i] = v;
        }
    for (i = 0; i < 6; i++) {          /* la tapa del cubo, a nivel del piso */
        suelo[i] = cubo[12 + i];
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
        GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_3D, n, 0, malla);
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

        sceGuStart(GU_DIRECT, lista);
        sceGuClearColor(niebla);
        sceGuClearDepth(0);
        sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

        sceGumMatrixMode(GU_PROJECTION);
        sceGumLoadIdentity();
        sceGumPerspective(65.0f, 16.0f / 9.0f, 0.5f, 120.0f);

        sceGumMatrixMode(GU_VIEW);
        sceGumLoadIdentity();
        sceGumRotateY(-giro);
        ScePspFVector3 ojo = { -x, -3.0f, -z };
        sceGumTranslate(&ojo);
        sceGumMatrixMode(GU_MODEL);

        ScePspFVector3 sol = { 0.4f, 0.8f, 0.3f };
        sceGuLight(0, GU_DIRECTIONAL, GU_DIFFUSE, &sol);
        sceGuLightColor(0, GU_DIFFUSE, 0xffa0c8e0);
        sceGuAmbient(0xff606060);
        sceGuFog(30.0f, 80.0f, niebla);
        sceGuEnable(GU_FOG);

        for (int j = 0; j < ALTO; j++)
            for (int i = 0; i < ANCHO; i++) {
                float cx = (i + 0.5f) * CELDA, cz = (j + 0.5f) * CELDA;
                float dx = cx - x, dz = cz - z;
                /* no dibujar lo lejano ni lo que quedó atrás */
                if (dx * dx + dz * dz > 80.0f * 80.0f) continue;
                if (dx * fx + dz * fz < -CELDA * 1.5f) continue;

                char c = mapa[j][i];
                dibujar(suelo, 6, cx, cz, CELDA, 1, CELDA,
                        c == 'P' ? 0xff408050 : 0xff484848);
                if (c >= '1' && c <= '6') {
                    unsigned int color = ((i + j) % 3 == 0) ? 0xff405090 :
                                         ((i + j) % 3 == 1) ? 0xff708090 : 0xff807060;
                    dibujar(cubo, 30, cx, cz, CELDA, (c - '0') * 4.0f, CELDA, color);
                }
            }

        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }
    return 0;
}
