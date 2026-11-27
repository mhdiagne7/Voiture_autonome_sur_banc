/* ---------------------------------------------------------------------------
 * touchpad.c — contrôleur tactile (CEG 3536, laboratoire 4, E4)
 *              — SQUELETTE À COMPLÉTER
 *
 * Repères (énoncé, 4.7 ; registres du contrôleur MPR121, À CONFIRMER dans la
 * fiche technique liée en annexe D du guide) :
 *   1. réinitialisation logicielle : 0x80 <- 0x63 ;
 *   2. mode arrêt : 0x5E <- 0x00 (obligatoire avant toute configuration) ;
 *   3. filtres de la ligne de base : registres 0x2B à 0x40 (valeurs de la note
 *      d'application) ;
 *   4. seuils de l'électrode i : toucher 0x41 + 2i, relâchement 0x42 + 2i
 *      (valeurs de départ 12 et 6) ;
 *   5. mise en service des 12 électrodes : 0x5E <- 0x8C, EN DERNIER.
 * Chaque écriture de registre est une transaction de deux octets de données
 * {registre, valeur}. tp_init est appelée avant la boucle principale : elle
 * peut enchaîner ses transactions (une quarantaine, environ 15 ms).
 * État des touches : registres 0x00 (électrodes 0 à 7) et 0x01 (électrodes 8
 * à 11), lus en UNE transaction (i2c_ecrire_lire) ; ne garder que 12 bits.
 * Vérification au débogueur : relire 0x5E et deux seuils après tp_init.
 *
 * Si le gestionnaire EXTI6 est écrit en C, il se place ici :
 *     void EXTI6_IRQHandler(void) { thi_flag = 1u; <effacer RPR1 et FPR1> }
 * (il n'est alors pas défini dans exti_l4.s).
 * ------------------------------------------------------------------------- */
#include "lab4.h"
#include "i2c.h"
#include "touchpad.h"

/* Table électrode -> touche, relevée sur la carte avec la commande « k »
 * (touches 0 à 9, Fn, Next/Back touchées dans l'ordre) : l'électrode i monte
 * le bit i de l'état lu (K,1 K,2 K,4 ... K,2048).
 * Valeurs : 0 à 9, TOUCHE_FN, TOUCHE_NEXT ; -1 = électrode sans touche connue. */
const int8_t tp_table[TP_N_ELECTRODES] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, TOUCHE_FN, TOUCHE_NEXT
};

/* écriture d'un registre du contrôleur : {registre, valeur} */
static bool ecrire_reg(uint8_t reg, uint8_t valeur)
{
    uint8_t d[2] = { reg, valeur };
    return i2c_ecrire(I2C_ADR_TOUCHPAD, d, 2u) == I2C_OK;
}

/* Filtres de la ligne de base, registres 0x2B à 0x35 (MPR121, note
 * d'application AN3944) : MHD, NHD, NCL, FDL pour les montées, les descentes
 * et le toucher. Les registres 0x36 à 0x40 (électrode de proximité) restent
 * à leur valeur de réinitialisation : la proximité n'est pas utilisée.      */
static const uint8_t filtres[11] = {
    0x01u, 0x01u, 0x0Eu, 0x00u,     /* 0x2B..0x2E : montée   (MHDR NHDR NCLR FDLR) */
    0x01u, 0x05u, 0x01u, 0x00u,     /* 0x2F..0x32 : descente (MHDF NHDF NCLF FDLF) */
    0x00u, 0x00u, 0x00u             /* 0x33..0x35 : toucher  (NHDT NCLT FDLT)      */
};

#define TP_SEUIL_TOUCHER     12u
#define TP_SEUIL_RELACHER    6u

bool tp_init(void)
{
    /* 1. réinitialisation logicielle, puis délai de reprise du composant
     *    (tp_init est appelée avant la boucle : delay_ms y est admis)      */
    if (!ecrire_reg(0x80u, 0x63u)) {
        return false;
    }
    delay_ms(1u);
    /* 2. mode arrêt, obligatoire avant toute configuration */
    if (!ecrire_reg(0x5Eu, 0x00u)) {
        return false;
    }
    /* 3. filtres de la ligne de base */
    for (uint32_t i = 0u; i < sizeof filtres; i++) {
        if (!ecrire_reg((uint8_t)(0x2Bu + i), filtres[i])) {
            return false;
        }
    }
    /* 4. seuils de toucher et de relâchement des 12 électrodes */
    for (uint32_t i = 0u; i < TP_N_ELECTRODES; i++) {
        if (!ecrire_reg((uint8_t)(0x41u + 2u * i), TP_SEUIL_TOUCHER) ||
            !ecrire_reg((uint8_t)(0x42u + 2u * i), TP_SEUIL_RELACHER)) {
            return false;
        }
    }
    /* anti-rebond interne nul, courant et durée de charge par défaut */
    if (!ecrire_reg(0x5Bu, 0x00u) || !ecrire_reg(0x5Cu, 0x10u) || !ecrire_reg(0x5Du, 0x20u)) {
        return false;
    }
    /* 5. mise en service des 12 électrodes, EN DERNIER (CL = 10 : suivi de
     *    la ligne de base, ELE_EN = 12) */
    return ecrire_reg(0x5Eu, 0x8Cu);
}

bool tp_lire(uint16_t *etat12)
{
    uint8_t reg = 0x00u;
    uint8_t d[2];

    /* registres 0x00 et 0x01 en une transaction : la lecture retire THI */
    if (i2c_ecrire_lire(I2C_ADR_TOUCHPAD, &reg, 1u, d, 2u) != I2C_OK) {
        return false;
    }
    *etat12 = (uint16_t)(((uint16_t)(d[1] & 0x0Fu) << 8) | d[0]);
    return true;
}

/* [FOURNI] un seul nouvel appui, et aucune autre électrode touchée */
int32_t tp_touche(uint16_t avant, uint16_t apres)
{
    uint32_t a = (uint32_t)apres & 0x0FFFu;
    uint32_t nouveaux = a & ~(uint32_t)avant;

    if (nouveaux == 0u || (a & (a - 1u)) != 0u) {
        return -1;                      /* rien de nouveau, ou plusieurs touches */
    }
    for (uint32_t i = 0u; i < TP_N_ELECTRODES; i++) {
        if (nouveaux == (1u << i)) {
            return tp_table[i];
        }
    }
    return -1;
}
