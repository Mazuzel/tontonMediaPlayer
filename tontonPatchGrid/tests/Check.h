#pragma once

// Check.h — harnais de test minimal partagé par les exécutables de test.
//
// Volontairement sans dépendance : une macro CHECK et un compteur global.

#include <cstdio>

namespace uptest {

inline int g_checks   = 0;
inline int g_failures = 0;

// Affiche le bilan et renvoie le code de sortie du processus.
inline int summary() {
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

} // namespace uptest

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++::uptest::g_checks;                                                    \
        if (! (cond)) {                                                          \
            ++::uptest::g_failures;                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
        }                                                                        \
    } while (0)
