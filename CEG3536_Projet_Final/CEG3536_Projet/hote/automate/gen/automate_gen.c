/* ---------------------------------------------------------------------------
 * automate_gen.c — GENERE par outils/automate.py 1.0 a partir de automate.json
 * Automate « vehicule », somme de la table : 4DE138B7
 * NE PAS MODIFIER A LA MAIN : corriger la table JSON, verifier, puis regenerer.
 * ------------------------------------------------------------------------- */
#include "automate_gen.h"

/* table[etat][entree] = etat suivant */
static const uint8_t table[AUTO_N_ETATS][AUTO_N_ENTREES] = {
    /* INIT               */ {   7,   8,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   1 },
    /* PRET               */ {   7,   8,   6,   1,   1,   1,   1,   1,   2,   3,   4,   5,   1 },
    /* MANUEL_AV          */ {   7,   8,   6,   6,   2,   2,   2,   1,   2,   2,   2,   2,   2 },
    /* MANUEL_AR          */ {   7,   8,   6,   6,   3,   3,   3,   1,   3,   3,   3,   3,   3 },
    /* AUTONOME_AV        */ {   7,   8,   6,   6,   6,   1,   4,   1,   4,   4,   4,   4,   4 },
    /* AUTONOME_AR        */ {   7,   8,   6,   6,   6,   1,   5,   1,   5,   5,   5,   5,   5 },
    /* ARRET_EVENEMENT    */ {   7,   8,   6,   6,   6,   6,   1,   6,   6,   6,   6,   6,   6 },
    /* ARRET_URGENCE      */ {   7,   7,   7,   7,   7,   7,   1,   7,   7,   7,   7,   7,   7 },
    /* DEFAUT             */ {   7,   8,   8,   8,   8,   8,   1,   8,   8,   8,   8,   8,   8 },
};

static const auto_sorties_t sorties[AUTO_N_ETATS] = {
    /* INIT               */ { 0, 0, 0, 1, 0, 5 },
    /* PRET               */ { 0, 0, 0, 1, 0, 0 },
    /* MANUEL_AV          */ { 1, 1, 0, 2, 0, 1 },
    /* MANUEL_AR          */ { 1, 2, 0, 3, 0, 2 },
    /* AUTONOME_AV        */ { 1, 1, 1, 2, 0, 1 },
    /* AUTONOME_AR        */ { 1, 2, 1, 3, 0, 2 },
    /* ARRET_EVENEMENT    */ { 0, 0, 0, 4, 2, 4 },
    /* ARRET_URGENCE      */ { 0, 0, 0, 4, 1, 3 },
    /* DEFAUT             */ { 0, 0, 0, 1, 3, 6 },
};

static const char *const noms_etats[AUTO_N_ETATS] = {
    "INIT", "PRET", "MANUEL_AV", "MANUEL_AR", "AUTONOME_AV", "AUTONOME_AR", "ARRET_EVENEMENT", "ARRET_URGENCE", "DEFAUT"
};
static const char *const noms_entrees[AUTO_N_ENTREES] = {
    "ESTOP", "DEFAUT", "THERMIQUE", "OBSTACLE", "FEU", "FIN", "ACQUIT", "ARRET", "DEPART_MAN_AV", "DEPART_MAN_AR", "DEPART_AUT_AV", "DEPART_AUT_AR", "INIT_OK"
};
static const char *const noms_sorties[AUTO_N_SORTIES] = {
    "moteur", "sens", "autonome", "del", "alarme", "etat_telem"
};

void automate_sorties(auto_etat_t e, auto_sorties_t *s)
{
    if (s != 0 && (uint32_t)e < AUTO_N_ETATS) {
        *s = sorties[e];
    }
}

auto_etat_t automate_transition(auto_etat_t e, auto_entree_t x, auto_sorties_t *s)
{
    if ((uint32_t)e < AUTO_N_ETATS && (uint32_t)x < AUTO_N_ENTREES) {
        e = (auto_etat_t)table[e][x];
    }
    automate_sorties(e, s);
    return e;
}

auto_entree_t automate_choisir(uint32_t masque)
{
    for (uint32_t i = 0u; i < AUTO_N_ENTREES; i++) {
        if (masque & (1u << i)) {
            return (auto_entree_t)i;
        }
    }
    return AUTO_N_ENTREES;
}

const char *automate_nom_etat(auto_etat_t e)
{
    return ((uint32_t)e < AUTO_N_ETATS) ? noms_etats[e] : "?";
}

const char *automate_nom_entree(auto_entree_t x)
{
    return ((uint32_t)x < AUTO_N_ENTREES) ? noms_entrees[x] : "-";
}

const char *automate_nom_sortie(uint32_t i)
{
    return (i < AUTO_N_SORTIES) ? noms_sorties[i] : 0;
}

uint32_t automate_valeur_sortie(const auto_sorties_t *s, uint32_t i)
{
    switch (i) {
    case 0u: return s->moteur;
    case 1u: return s->sens;
    case 2u: return s->autonome;
    case 3u: return s->del;
    case 4u: return s->alarme;
    case 5u: return s->etat_telem;
    default: return 0u;
    }
}

/* Seconde copie de la table, sous une autre forme : triplets (etat, entree,
 * etat suivant) et somme des sorties de l'etat suivant. */
typedef struct { uint8_t e, x, suivant, somme_sorties; } auto_ref_t;
static const auto_ref_t reference[] = {
    {0,0,7,8}, {0,1,8,10}, {0,2,0,6}, {0,3,0,6}, {0,4,0,6}, {0,5,0,6},
    {0,6,0,6}, {0,7,0,6}, {0,8,0,6}, {0,9,0,6}, {0,10,0,6}, {0,11,0,6},
    {0,12,1,1}, {1,0,7,8}, {1,1,8,10}, {1,2,6,10}, {1,3,1,1}, {1,4,1,1},
    {1,5,1,1}, {1,6,1,1}, {1,7,1,1}, {1,8,2,5}, {1,9,3,8}, {1,10,4,6},
    {1,11,5,9}, {1,12,1,1}, {2,0,7,8}, {2,1,8,10}, {2,2,6,10}, {2,3,6,10},
    {2,4,2,5}, {2,5,2,5}, {2,6,2,5}, {2,7,1,1}, {2,8,2,5}, {2,9,2,5},
    {2,10,2,5}, {2,11,2,5}, {2,12,2,5}, {3,0,7,8}, {3,1,8,10}, {3,2,6,10},
    {3,3,6,10}, {3,4,3,8}, {3,5,3,8}, {3,6,3,8}, {3,7,1,1}, {3,8,3,8},
    {3,9,3,8}, {3,10,3,8}, {3,11,3,8}, {3,12,3,8}, {4,0,7,8}, {4,1,8,10},
    {4,2,6,10}, {4,3,6,10}, {4,4,6,10}, {4,5,1,1}, {4,6,4,6}, {4,7,1,1},
    {4,8,4,6}, {4,9,4,6}, {4,10,4,6}, {4,11,4,6}, {4,12,4,6}, {5,0,7,8},
    {5,1,8,10}, {5,2,6,10}, {5,3,6,10}, {5,4,6,10}, {5,5,1,1}, {5,6,5,9},
    {5,7,1,1}, {5,8,5,9}, {5,9,5,9}, {5,10,5,9}, {5,11,5,9}, {5,12,5,9},
    {6,0,7,8}, {6,1,8,10}, {6,2,6,10}, {6,3,6,10}, {6,4,6,10}, {6,5,6,10},
    {6,6,1,1}, {6,7,6,10}, {6,8,6,10}, {6,9,6,10}, {6,10,6,10}, {6,11,6,10},
    {6,12,6,10}, {7,0,7,8}, {7,1,7,8}, {7,2,7,8}, {7,3,7,8}, {7,4,7,8},
    {7,5,7,8}, {7,6,1,1}, {7,7,7,8}, {7,8,7,8}, {7,9,7,8}, {7,10,7,8},
    {7,11,7,8}, {7,12,7,8}, {8,0,7,8}, {8,1,8,10}, {8,2,8,10}, {8,3,8,10},
    {8,4,8,10}, {8,5,8,10}, {8,6,1,1}, {8,7,8,10}, {8,8,8,10}, {8,9,8,10},
    {8,10,8,10}, {8,11,8,10}, {8,12,8,10},
};

uint32_t automate_autotest(void)
{
    uint32_t ecarts = 0u;
    for (uint32_t i = 0u; i < sizeof reference / sizeof reference[0]; i++) {
        auto_sorties_t s;
        uint32_t somme = 0u;
        auto_etat_t suivant = automate_transition((auto_etat_t)reference[i].e,
                                                  (auto_entree_t)reference[i].x, &s);
        for (uint32_t k = 0u; k < AUTO_N_SORTIES; k++) {
            somme += automate_valeur_sortie(&s, k);
        }
        if ((uint32_t)suivant != reference[i].suivant || (somme & 0xFFu) != reference[i].somme_sorties) {
            ecarts++;
        }
    }
    return ecarts;
}
