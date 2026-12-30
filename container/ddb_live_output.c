/* Se enlaza solo en modo debug. Sin consola, C y C++ guardan la salida en un buffer: los logs llegarian
   tarde y, si la app se cae, se perderian los ultimos, que son los que importan. */
#include <stdio.h>
__attribute__((constructor)) static void ddb_live_output(void) {
#ifdef _WIN32
    setvbuf(stdout, NULL, _IONBF, 0); /* Windows no tiene buffer por linea */
#else
    setvbuf(stdout, NULL, _IOLBF, BUFSIZ);
#endif
}
