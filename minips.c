/* minips.c -- Laboratorio final de Sistemas Operativos 2026B
 * Integrante: Juan José Herrera Rengifo (código 1109186421)
 * Compilar: gcc -Wall -Wextra -std=gnu99 -o minips minips.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <dirent.h>

typedef struct {
    int pid, ppid;
    char nombre[64];
    char estado;
    long rss_kb;
    long cs_vol, cs_inv;
} InfoProc;

/* Lee /proc/<pid>/status y llena *p. Retorna 0 si pudo, -1 si el proceso ya no existe. */
static int leer_proceso(int pid, InfoProc *p)
{
    char ruta[64];
    char linea[256];
    int tiene_nombre = 0;
    FILE *f;

    /* Poner todo en cero: los hilos del kernel no tienen VmRSS, asi quedan en 0. */
    memset(p, 0, sizeof *p);
    p->pid = pid;

    /* Construir la ruta y abrir el archivo. Si falla, el proceso pudo terminar. */
    if (snprintf(ruta, sizeof ruta, "/proc/%d/status", pid) >= (int)sizeof ruta)
        return -1;
    f = fopen(ruta, "r");
    if (f == NULL)
        return -1;

    /* Leer linea por linea y extraer cada campo que nos interesa. */
    while (fgets(linea, sizeof linea, f) != NULL) {
        long valor;
        int entero;
        char buf[64];

        if (sscanf(linea, "Name: %63[^\n]", buf) == 1) {
            strncpy(p->nombre, buf, sizeof p->nombre - 1);
            p->nombre[sizeof p->nombre - 1] = '\0';
            tiene_nombre = 1;
        } else if (sscanf(linea, "State: %c", &p->estado) == 1) {
            /* estado ya guardado en p->estado */
        } else if (sscanf(linea, "PPid: %d", &entero) == 1) {
            p->ppid = entero;
        } else if (sscanf(linea, "VmRSS: %ld", &valor) == 1) {
            p->rss_kb = valor;
        } else if (sscanf(linea, "voluntary_ctxt_switches: %ld", &valor) == 1) {
            p->cs_vol = valor;
        } else if (sscanf(linea, "nonvoluntary_ctxt_switches: %ld", &valor) == 1) {
            p->cs_inv = valor;
        }
    }

    /* Si el proceso murio a mitad de la lectura, no hay Name: lo omitimos. */
    if (ferror(f) || !tiene_nombre) {
        fclose(f);
        return -1;
    }
    if (fclose(f) == EOF)
        return -1;
    return 0;
}

int main(void)
{
    DIR *dir;
    struct dirent *ent;
    InfoProc p;
    long total_procesos = 0;
    long rss_total = 0;

    /* Abrir /proc y verificar el retorno. */
    dir = opendir("/proc");
    if (dir == NULL) {
        perror("opendir /proc");
        return EXIT_FAILURE;
    }

    printf("%6s %6s %-16s %s %10s %8s %8s\n",
           "PID", "PPID", "NOMBRE", "E", "RSS(KiB)", "VOL", "INV");

    /* Recorrer las entradas de /proc; solo nos interesan las numericas (PIDs). */
    errno = 0;
    while ((ent = readdir(dir)) != NULL) {
        int pid;

        if (!isdigit((unsigned char)ent->d_name[0]))
            continue;

        pid = (int)strtol(ent->d_name, NULL, 10);
        if (leer_proceso(pid, &p) != 0)
            continue;  /* el proceso desaparecio entre listar y leer */

        printf("%6d %6d %-16.16s %c %10ld %8ld %8ld\n",
               p.pid, p.ppid, p.nombre, p.estado,
               p.rss_kb, p.cs_vol, p.cs_inv);

        total_procesos++;
        rss_total += p.rss_kb;
    }
    if (errno != 0)
        perror("readdir /proc");

    printf("Procesos: %ld | RSS total: %ld KiB\n", total_procesos, rss_total);

    if (closedir(dir) == -1) {
        perror("closedir");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
