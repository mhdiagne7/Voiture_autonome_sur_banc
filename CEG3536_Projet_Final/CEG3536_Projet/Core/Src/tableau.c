/* ---------------------------------------------------------------------------
 * tableau.c — formatage du tableau de bord (CEG 3536, laboratoire 4, E3, E8)
 *             — SQUELETTE À COMPLÉTER
 * AUCUN accès matériel, aucun en-tête CMSIS, pas de printf : ce fichier est
 * compilé tel quel sur la cible et sur hôte (hote/test_tableau.c, E11).
 * Les formats sont définis dans tableau.h ; l'autotest (tableau_test.c) en
 * vérifie six cas — les faire passer sur hôte AVANT de brancher l'afficheur.
 * ------------------------------------------------------------------------- */
#include "tableau.h"

/* [FOURNI] remplit une ligne de 16 espaces, terminée par '\0' */
static void ligne_vide(char l[17])
{
    for (uint32_t i = 0u; i < 16u; i++) {
        l[i] = ' ';
    }
    l[16] = '\0';
}

/* [FOURNI] copie s dans l à partir de la colonne col, sans dépasser 16 ni
 * écrire le '\0' de s ; retourne la colonne qui suit                          */
static uint32_t placer(char l[17], uint32_t col, const char *s)
{
    while (*s != '\0' && col < 16u) {
        l[col++] = *s++;
    }
    return col;
}

/* Écrit x10 / 10 avec une décimale, cadré à droite sur largeur caractères, à
 * partir de la colonne col ; retourne la colonne qui suit.
 * Exemples (largeur 6) : 2453 -> " 245.3" ; 0 -> "   0.0" ; -52 -> "  -5.2".
 * Les chiffres sont produits de droite à gauche : dixième, point, unités, puis
 * le reste ; le signe vient juste avant le premier chiffre ; le reste est en
 * espaces. Une valeur trop large est tronquée à gauche.                       */
static uint32_t placer_fixe1(char l[17], uint32_t col, int32_t x10, uint32_t largeur)
{
    char tmp[16];
    uint32_t n = 0u;
    uint32_t v = (x10 < 0) ? (uint32_t)(-(int64_t)x10) : (uint32_t)x10;

    tmp[n++] = (char)('0' + v % 10u);   /* dixième */
    v /= 10u;
    tmp[n++] = '.';
    do {                                /* partie entière, au moins un chiffre */
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0u && n < sizeof tmp);
    if (x10 < 0 && n < sizeof tmp) {
        tmp[n++] = '-';
    }
    for (uint32_t i = 0u; i < largeur; i++) {      /* cadrage à droite */
        uint32_t k = largeur - 1u - i;             /* position depuis la droite */
        if (col + i < 16u) {
            l[col + i] = (k < n) ? tmp[k] : ' ';
        }
    }
    return col + largeur;
}

/* entier sur trois chiffres avec zéros de tête (000 à 999) */
static uint32_t placer_3chiffres(char l[17], uint32_t col, uint32_t v)
{
    if (v > 999u) {
        v = 999u;
    }
    l[col]      = (char)('0' + v / 100u);
    l[col + 1u] = (char)('0' + (v / 10u) % 10u);
    l[col + 2u] = (char)('0' + v % 10u);
    return col + 3u;
}

static const char *texte_etat(const etat_vehicule_t *v)
{
    switch (v->etat) {
    case ETAT_ARRET:            return (v->cause == CAUSE_FIN) ? "FIN" : "ARRET";
    case ETAT_MARCHE_AVANT:
    case ETAT_MARCHE_ARRIERE:   return "MARCHE";
    case ETAT_ARRET_URGENCE:    return "URGENCE";
    case ETAT_ARRET_EVENEMENT:
        switch (v->cause) {
        case CAUSE_OBSTACLE:    return "OBSTACLE";
        case CAUSE_FEU:         return "FEU ROUGE";
        case CAUSE_DEFAUT:      return "DEFAUT";
        default:                return "ARRET";
        }
    default:                    return "ARRET";
    }
}

static const char *texte_sens(uint32_t etat)
{
    if (etat == ETAT_MARCHE_AVANT)   { return "AV"; }
    if (etat == ETAT_MARCHE_ARRIERE) { return "AR"; }
    return "--";
}

/* "MMM SS EEEEEEEEE" */
static void ligne_etat(const etat_vehicule_t *v, char l[17])
{
    placer(l, 0u, (v->mode == MODE_AUTONOME) ? "AUT" : "MAN");
    placer(l, 4u, texte_sens(v->etat));
    placer(l, 7u, texte_etat(v));
}

/* "Cccc% Vvvvv.v Pp" */
static void ligne_vitesse(const etat_vehicule_t *v, char l[17])
{
    /* dixièmes de tr/min, arrondis au plus proche */
    uint32_t rpm_x10 = (uint32_t)(((uint64_t)v->vitesse_rpm_q16 * 10u + 32768u) >> 16);
    uint32_t p = v->plafond_pct / 10u;

    l[0] = 'C';
    placer_3chiffres(l, 1u, v->consigne_pct);
    l[4] = '%';
    l[6] = 'V';
    placer_fixe1(l, 7u, (int32_t)rpm_x10, 6u);
    l[14] = 'P';
    l[15] = (v->plafond_pct >= 100u) ? 'X' : (char)('0' + ((p == 0u) ? 1u : p));
}

void tableau_formater(const etat_vehicule_t *v, const env_mesure_t *m,
                      uint32_t page, char l1[17], char l2[17])
{
    ligne_vide(l1);
    ligne_vide(l2);

    if (page == PAGE_CAPTEURS) {
        /* "Tttt.tC  Hhhh.h%" et "Ppppp.phPa Aaa.a" */
        l1[0] = 'T';
        l1[9] = 'H';
        l2[0] = 'P';
        if (m->valide) {
            placer_fixe1(l1, 1u, m->t_c10, 5u);
            placer_fixe1(l1, 10u, (int32_t)m->h_x10, 5u);
            placer_fixe1(l2, 1u, (int32_t)m->p_hpa_x10, 6u);
        } else {
            placer(l1, 1u, " --.-");
            placer(l1, 10u, " --.-");
            placer(l2, 1u, " ---.-");
        }
        l1[6] = 'C';
        l1[15] = '%';
        placer(l2, 7u, "hPa");
        l2[11] = 'A';
        placer_fixe1(l2, 12u, m->ta_c10, 4u);
        return;
    }

    if (page == PAGE_VERROU) {
        placer(l1, 0u, "VERROU");
    } else {
        ligne_etat(v, l1);
    }
    ligne_vitesse(v, l2);
}

uint8_t tableau_del(const etat_vehicule_t *v)
{
    uint8_t image = 0u;

    if (v->drapeaux & DRAPEAU_LIMITATION) { image |= DEL_Y1; }
    if (v->mode == MODE_AUTONOME)         { image |= DEL_Y2; }
    if (v->drapeaux & DRAPEAU_TOUCH)      { image |= DEL_Y3; }
    if (v->drapeaux & DRAPEAU_FIN)        { image |= DEL_Y4; }
    if (v->drapeaux & DRAPEAU_FEU)        { image |= DEL_R1; }
    if (v->drapeaux & DRAPEAU_OBSTACLE)   { image |= DEL_R2; }
    if (v->drapeaux & DRAPEAU_DEFAUT)     { image |= DEL_R3; }
    if (v->etat == ETAT_ARRET_URGENCE)    { image |= DEL_R4; }
    return image;
}
