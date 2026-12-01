/*
 * Laboratorio 1 - Sistemas Operativos 2026B
 * Universidad Santiago de Cali
 * Comunicacion cooperativa entre procesos con Memoria Compartida y FIFO
 *
 * Basado en el codigo base entregado en clase (Lab1_IPC.md) y en la guia
 * Lab1_IPC_Hints.md (opcion A: un solo lector del FIFO + buffer de un elemento
 * protegido con semaforos POSIX).
 *
 * Flujo de datos:
 *   Productor --(FIFO)--> Consumidor 1 (a*b) --(memoria compartida)--> Consumidor 2 (a+b)
 *
 * Sincronizacion (semaforos POSIX dentro de la memoria compartida, pshared = 1):
 *   vacio (inicia en 1): el Consumidor 1 espera aqui antes de escribir un par.
 *   lleno (inicia en 0): el Consumidor 2 espera aqui antes de leer un par.
 *   fin = 1          : avisa al Consumidor 2 que ya no hay mas datos.
 *
 * Compilar:  gcc -Wall -pthread -o lab_ipc lab_ipc.c
 * Ejecutar:  ./lab_ipc
 *
 * Demostracion del problema SIN sincronizacion (pregunta 4):
 *   gcc -Wall -pthread -DSIN_SINCRONIZACION -o lab_ipc_sin_sync lab_ipc.c
 *   ./lab_ipc_sin_sync
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <string.h>
#include <sys/wait.h>
#include <errno.h>
#include <semaphore.h>

#define FIFO_FILE   "canal_fifo"
#define SHM_KEY     1234
#define BUFFER_SIZE 128
#define N_PARES     5

typedef struct {
    int a;
    int b;
    int resultado_mul;
    int resultado_sum;
    int listo;      /* 1 = hay un par sin procesar por el Consumidor 2, 0 = ya se proceso */
    int fin;        /* 1 = el Consumidor 1 ya no enviara mas pares */
    sem_t vacio;    /* espacios libres en el buffer (0 o 1) */
    sem_t lleno;    /* pares disponibles para el Consumidor 2 (0 o 1) */
} DatosCompartidos;

#ifndef SIN_SINCRONIZACION
/* sem_wait que reintenta si una senal interrumpe la espera */
static void esperar(sem_t *s) {
    while (sem_wait(s) < 0) {
        if (errno != EINTR) {
            perror("Error en sem_wait");
            exit(1);
        }
    }
}
#endif

/* Lee exactamente 'tam' bytes del FIFO (o menos si llega EOF). */
static ssize_t leer_completo(int fd, char *buf, size_t tam) {
    size_t total = 0;
    while (total < tam) {
        ssize_t n = read(fd, buf + total, tam - total);
        if (n == 0) break;                 /* EOF: el productor cerro el FIFO */
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        total += (size_t) n;
    }
    return (ssize_t) total;
}

/* Agrega un valor al arreglo dinamico; duplica la capacidad con realloc si se llena. */
static int *agregar_resultado(int *arr, int *n, int *capacidad, int valor) {
    if (*n == *capacidad) {
        int nueva = (*capacidad) * 2;
        int *tmp = (int *) realloc(arr, nueva * sizeof(int));
        if (tmp == NULL) {
            perror("Error en realloc");
            free(arr);
            exit(1);
        }
        arr = tmp;
        *capacidad = nueva;
    }
    arr[(*n)++] = valor;
    return arr;
}

static void imprimir_resultados(const char *quien, const char *op, const int *arr, int n) {
    int i;
    printf("[%s] Resultados de %s (%d):", quien, op, n);
    for (i = 0; i < n; i++)
        printf(" %d", arr[i]);
    printf("\n");
    fflush(stdout);
}

/* ---------------- Consumidor 1: unico lector del FIFO, calcula a*b ---------------- */
static void consumidor_mul(DatosCompartidos *mem) {
    char buffer[BUFFER_SIZE];
    int capacidad = 2, n = 0, a, b;
    int *resultados;
    int fd = open(FIFO_FILE, O_RDONLY);   /* se bloquea hasta que el productor abra para escritura */

    if (fd < 0) {
        perror("Error abriendo FIFO para lectura");
        exit(1);
    }

    resultados = (int *) malloc(capacidad * sizeof(int));
    if (resultados == NULL) {
        perror("Error en malloc (consumidor 1)");
        close(fd);
        exit(1);
    }

    /* read() bloquea mientras el FIFO este vacio y devuelve 0 cuando el productor lo cierra */
    while (leer_completo(fd, buffer, BUFFER_SIZE) == BUFFER_SIZE) {
        if (sscanf(buffer, "%d %d", &a, &b) != 2) {
            fprintf(stderr, "[Consumidor 1] Mensaje invalido: %s\n", buffer);
            continue;
        }

#ifndef SIN_SINCRONIZACION
        esperar(&mem->vacio);          /* esperar a que el Consumidor 2 libere el buffer */
#endif
        mem->a = a;                    /* --- seccion critica --- */
        mem->b = b;
        mem->resultado_mul = a * b;
        mem->listo = 1;
#ifndef SIN_SINCRONIZACION
        sem_post(&mem->lleno);         /* avisar al Consumidor 2 que hay un par */
#endif

        resultados = agregar_resultado(resultados, &n, &capacidad, a * b);
        printf("[Consumidor 1 | PID %d] %d x %d = %d\n", getpid(), a, b, a * b);
        fflush(stdout);
    }

    /* Se agotaron los datos: avisar al Consumidor 2 para que termine */
#ifndef SIN_SINCRONIZACION
    esperar(&mem->vacio);
    mem->fin = 1;
    sem_post(&mem->lleno);
#else
    *(volatile int *) &mem->fin = 1;
#endif

    close(fd);
    imprimir_resultados("Consumidor 1", "multiplicacion", resultados, n);
    free(resultados);
    shmdt(mem);
    exit(0);
}

/* ------- Consumidor 2: toma cada par de la memoria compartida y calcula a+b ------- */
static void consumidor_sum(DatosCompartidos *mem) {
    int capacidad = 2, n = 0, a, b, suma;
    int *resultados = (int *) malloc(capacidad * sizeof(int));

    if (resultados == NULL) {
        perror("Error en malloc (consumidor 2)");
        exit(1);
    }

#ifndef SIN_SINCRONIZACION
    for (;;) {
        esperar(&mem->lleno);          /* bloqueado (sin gastar CPU) hasta que haya un par */
        if (mem->fin)
            break;
        a = mem->a;                    /* --- seccion critica --- */
        b = mem->b;
        suma = a + b;
        mem->resultado_sum = suma;
        mem->listo = 0;
        sem_post(&mem->vacio);         /* el buffer queda libre para el siguiente par */

        resultados = agregar_resultado(resultados, &n, &capacidad, suma);
        printf("[Consumidor 2 | PID %d] %d + %d = %d\n", getpid(), a, b, suma);
        fflush(stdout);
    }
#else
    /* SIN sincronizacion: lee la memoria cuando quiere, sin saber si hay un dato nuevo.
       Se pierden pares (no alcanza a verlos) y se leen datos viejos o vacios. */
    while (!*(volatile int *) &mem->fin) {
        a = *(volatile int *) &mem->a;
        b = *(volatile int *) &mem->b;
        suma = a + b;
        mem->resultado_sum = suma;
        resultados = agregar_resultado(resultados, &n, &capacidad, suma);
        printf("[Consumidor 2 | PID %d] %d + %d = %d  (sin sincronizacion)\n", getpid(), a, b, suma);
        fflush(stdout);
        usleep(1500000);               /* el consumidor es mas lento que el productor */
    }
#endif

    imprimir_resultados("Consumidor 2", "suma", resultados, n);
    free(resultados);
    shmdt(mem);
    exit(0);
}

int main(void) {
    int shm_id, i, estado;
    DatosCompartidos *mem;
    pid_t pid_prod, pid_cons1, pid_cons2, pid;

    /* Crear memoria compartida */
    shm_id = shmget(SHM_KEY, sizeof(DatosCompartidos), IPC_CREAT | 0666);
    if (shm_id < 0) {
        perror("Error creando memoria compartida (si quedo un segmento viejo: ipcs -m / ipcrm -m <id>)");
        exit(1);
    }

    mem = (DatosCompartidos *) shmat(shm_id, NULL, 0);
    if (mem == (DatosCompartidos *) -1) {
        perror("Error asociando memoria compartida");
        exit(1);
    }

    /* Estado inicial limpio y semaforos compartidos entre procesos (pshared = 1) */
    memset(mem, 0, sizeof(DatosCompartidos));
    if (sem_init(&mem->vacio, 1, 1) < 0 || sem_init(&mem->lleno, 1, 0) < 0) {
        perror("Error inicializando semaforos");
        shmdt(mem);
        shmctl(shm_id, IPC_RMID, NULL);
        exit(1);
    }

    /* Crear FIFO si no existe */
    if (mkfifo(FIFO_FILE, 0666) < 0 && errno != EEXIST) {
        perror("Error creando FIFO");
        shmdt(mem);
        shmctl(shm_id, IPC_RMID, NULL);
        exit(1);
    }

    printf("[Padre | PID %d] Memoria compartida id=%d, FIFO '%s' creado\n",
           getpid(), shm_id, FIFO_FILE);
    fflush(stdout);

    pid_prod = fork();
    if (pid_prod < 0) {
        perror("Error en fork (productor)");
        exit(1);
    }

    if (pid_prod == 0) {
        /* ---------------- Proceso Productor ---------------- */
        int fd = open(FIFO_FILE, O_WRONLY);   /* se bloquea hasta que haya un lector */
        if (fd < 0) {
            perror("Error abriendo FIFO para escritura");
            exit(1);
        }

        for (i = 1; i <= N_PARES; i++) {
            int a = i, b = i + 2;
            char buffer[BUFFER_SIZE];
            memset(buffer, 0, BUFFER_SIZE);
            snprintf(buffer, BUFFER_SIZE, "%d %d", a, b);
            /* Mensajes de tamano fijo: cada write es atomico (128 <= PIPE_BUF)
               y el lector sabe donde termina cada mensaje */
            if (write(fd, buffer, BUFFER_SIZE) != BUFFER_SIZE) {
                perror("Error escribiendo en el FIFO");
                break;
            }
            printf("[Productor | PID %d] Enviado: %s\n", getpid(), buffer);
            fflush(stdout);
            sleep(1);
        }

        close(fd);   /* el Consumidor 1 recibira EOF (read = 0) */
        shmdt(mem);
        exit(0);
    } else {
        /* Crear dos consumidores */
        pid_cons1 = fork();
        if (pid_cons1 < 0) {
            perror("Error en fork (consumidor 1)");
            exit(1);
        }
        if (pid_cons1 == 0) {
            consumidor_mul(mem);      /* Primer consumidor: multiplicacion */
        } else {
            pid_cons2 = fork();
            if (pid_cons2 < 0) {
                perror("Error en fork (consumidor 2)");
                exit(1);
            }
            if (pid_cons2 == 0) {
                consumidor_sum(mem);  /* Segundo consumidor: suma */
            }
        }
    }

    /* El proceso padre espera a los tres hijos (evita procesos zombis) */
    for (i = 0; i < 3; i++) {
        pid = wait(&estado);
        if (pid > 0)
            printf("[Padre] Hijo %d terminado (codigo %d)\n",
                   pid, WIFEXITED(estado) ? WEXITSTATUS(estado) : -1);
    }

    /* Liberar recursos: semaforos, memoria compartida y FIFO */
    sem_destroy(&mem->vacio);
    sem_destroy(&mem->lleno);
    shmdt(mem);
    if (shmctl(shm_id, IPC_RMID, NULL) < 0)
        perror("Error eliminando memoria compartida");
    if (unlink(FIFO_FILE) < 0)
        perror("Error eliminando FIFO");

    printf("[Padre] Recursos liberados. Fin del programa.\n");
    return 0;
}