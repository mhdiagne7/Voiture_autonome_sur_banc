/* ---------------------------------------------------------------------------
 * lcd.c — afficheur 16 x 2 (I2C_ADR_LCD) et rétroéclairage RVB (I2C_ADR_RVB)
 *         (CEG 3536, laboratoire 4, E3) — SQUELETTE À COMPLÉTER
 *
 * Repères (énoncé, 4.7 ; valeurs à confirmer dans la fiche du AiP31068L) :
 *   - attendre LCD_DEMARRAGE_MS après la mise sous tension ;
 *   - commande : deux octets {0x80, commande} ; caractère : {0x40, caractère} ;
 *   - séquence : 0x28 (deux lignes), 0x0C (afficheur allumé, sans curseur),
 *     0x01 (effacement, puis 2 ms d'attente), 0x06 (mode d'entrée) ;
 *   - position du curseur : 0x80 | (colonne + 0x40 x ligne) ;
 *   - rétroéclairage : {0x01, rouge}, {0x02, vert}, {0x03, bleu} à I2C_ADR_RVB.
 * Contraintes : une transaction par appel de lcd_step, six octets au plus sur
 * le bus (E11), aucune attente bloquante (les délais se comptent en ticks_ms).
 * Après un caractère, le curseur de l'afficheur avance d'une colonne : une
 * nouvelle position n'est nécessaire que si le prochain caractère à écrire
 * n'est pas à la suite du précédent.
 * En cas d'erreur (module absent, E12) : compter l'échec, puis, quand le
 * module répond de nouveau, tout réécrire (image_invalider) — et relancer
 * l'initialisation si l'afficheur a perdu son alimentation.
 * ------------------------------------------------------------------------- */
#include "lab4.h"
#include "i2c.h"
#include "lcd.h"

#define CAR_INCONNU     0xFFu       /* jamais demandé : force la réécriture    */
#define CURSEUR_INCONNU (LCD_LIGNES * LCD_COLONNES)

/* images [FOURNI] */
static uint8_t voulu[LCD_LIGNES][LCD_COLONNES];     /* demandé par lcd_ligne   */
static uint8_t montre[LCD_LIGNES][LCD_COLONNES];    /* connu de l'afficheur    */
static uint8_t rvb_voulu[3], rvb_montre[3];
static uint8_t rvb_connu[3];                        /* 0 = composante à envoyer */

/* séquence d'initialisation : phases à compléter au besoin */
typedef enum {
    LCD_ATTENTE,        /* délai de mise sous tension                          */
    LCD_FONCTION,       /* 0x28                                                */
    LCD_ALLUMAGE,       /* 0x0C                                                */
    LCD_EFFACEMENT,     /* 0x01, puis 2 ms                                     */
    LCD_MODE,           /* 0x06                                                */
    LCD_PRET
} lcd_phase_t;

static lcd_phase_t phase;
static uint32_t    t_phase;         /* ticks_ms à l'entrée dans la phase       */
static uint32_t    curseur;         /* ligne x 16 + colonne, ou CURSEUR_INCONNU */
static uint32_t    echecs;
static uint32_t    en_panne;        /* 1 après un échec, jusqu'au prochain succès */
static uint32_t    vers_lcd;        /* 1 si la dernière transaction visait 0x3E   */

/* [FOURNI] force la réécriture complète (après l'initialisation ou une panne) */
static void image_invalider(void)
{
    for (uint32_t l = 0u; l < LCD_LIGNES; l++) {
        for (uint32_t c = 0u; c < LCD_COLONNES; c++) {
            montre[l][c] = CAR_INCONNU;
        }
    }
    rvb_connu[0] = rvb_connu[1] = rvb_connu[2] = 0u;
    curseur = CURSEUR_INCONNU;
}

/* [FOURNI] */
void lcd_init(void)
{
    for (uint32_t l = 0u; l < LCD_LIGNES; l++) {
        for (uint32_t c = 0u; c < LCD_COLONNES; c++) {
            voulu[l][c] = (uint8_t)' ';
        }
    }
    rvb_voulu[0] = rvb_voulu[1] = rvb_voulu[2] = 0u;
    image_invalider();
    phase = LCD_ATTENTE;
    t_phase = ticks_ms;
    echecs = 0u;
    en_panne = 0u;
}

/* [FOURNI] */
void lcd_ligne(uint32_t ligne, const char *texte16)
{
    uint32_t c = 0u;

    if (ligne >= LCD_LIGNES) {
        return;
    }
    while (c < LCD_COLONNES && texte16[c] != '\0') {
        voulu[ligne][c] = (uint8_t)texte16[c];
        c++;
    }
    while (c < LCD_COLONNES) {
        voulu[ligne][c++] = (uint8_t)' ';
    }
}

/* [FOURNI] */
void lcd_couleur(uint8_t r, uint8_t v, uint8_t b)
{
    rvb_voulu[0] = r;
    rvb_voulu[1] = v;
    rvb_voulu[2] = b;
}

/* [FOURNI] */
bool lcd_pret(void)
{
    return phase == LCD_PRET;
}

/* [FOURNI] */
bool lcd_a_jour(void)
{
    if (phase != LCD_PRET) {
        return false;
    }
    for (uint32_t i = 0u; i < 3u; i++) {
        if (!rvb_connu[i] || rvb_montre[i] != rvb_voulu[i]) {
            return false;
        }
    }
    for (uint32_t l = 0u; l < LCD_LIGNES; l++) {
        for (uint32_t c = 0u; c < LCD_COLONNES; c++) {
            if (montre[l][c] != voulu[l][c]) {
                return false;
            }
        }
    }
    return true;
}

/* [FOURNI] */
uint32_t lcd_echecs(void)
{
    return echecs;
}


/* {0x80, commande} : une transaction de deux octets de données */
static bool commande(uint8_t c)
{
    uint8_t d[2] = { 0x80u, c };
    vers_lcd = 1u;
    return i2c_ecrire(I2C_ADR_LCD, d, 2u) == I2C_OK;
}

/* {0x40, caractère} */
static bool caractere(uint8_t c)
{
    uint8_t d[2] = { 0x40u, c };
    vers_lcd = 1u;
    return i2c_ecrire(I2C_ADR_LCD, d, 2u) == I2C_OK;
}

/* résultat d'un appel : aucune transaction, transaction réussie ou échouée */
typedef enum { RIEN = 0, REUSSI, ECHOUE } resultat_t;

/* une étape de la séquence d'initialisation (au plus une commande) */
static resultat_t init_etape(void)
{
    uint32_t ecoule = ticks_ms - t_phase;
    lcd_phase_t suivante;
    uint8_t c;

    switch (phase) {
    case LCD_ATTENTE:                   /* délai de mise sous tension */
        if (ecoule >= LCD_DEMARRAGE_MS) {
            phase = LCD_FONCTION;
            t_phase = ticks_ms;
        }
        return RIEN;
    case LCD_FONCTION:   c = 0x28u; suivante = LCD_ALLUMAGE;   break;  /* 2 lignes, 5 x 8   */
    case LCD_ALLUMAGE:   c = 0x0Cu; suivante = LCD_EFFACEMENT; break;  /* allumé, sans curseur */
    case LCD_EFFACEMENT: c = 0x01u; suivante = LCD_MODE;       break;  /* effacement        */
    case LCD_MODE:
        if (ecoule < 3u) {              /* 2 ms après l'effacement (+1 tick de marge) */
            return RIEN;
        }
        c = 0x06u; suivante = LCD_PRET; /* curseur qui avance, sans décalage */
        break;
    default:
        return RIEN;
    }
    if (!commande(c)) {
        return ECHOUE;
    }
    phase = suivante;
    t_phase = ticks_ms;
    if (phase == LCD_PRET) {
        image_invalider();              /* écran effacé : tout est à écrire */
    }
    return REUSSI;
}

/* une composante de couleur, une position ou un caractère */
static resultat_t image_etape(void)
{
    uint32_t i, l, c;

    for (i = 0u; i < 3u; i++) {         /* 1. une composante de couleur ? */
        if (!rvb_connu[i] || rvb_montre[i] != rvb_voulu[i]) {
            uint8_t d[2] = { (uint8_t)(i + 1u), rvb_voulu[i] };   /* registres 0x01..0x03 */
            vers_lcd = 0u;
            if (i2c_ecrire(I2C_ADR_RVB, d, 2u) != I2C_OK) {
                return ECHOUE;
            }
            rvb_montre[i] = rvb_voulu[i];
            rvb_connu[i] = 1u;
            return REUSSI;
        }
    }
    for (i = 0u; i < LCD_LIGNES * LCD_COLONNES; i++) {   /* 2. caractère qui diffère */
        l = i / LCD_COLONNES;
        c = i % LCD_COLONNES;
        if (montre[l][c] != voulu[l][c]) {
            break;
        }
    }
    if (i == LCD_LIGNES * LCD_COLONNES) {
        return RIEN;                    /* image à jour */
    }
    if (curseur != i) {                 /* position : 0x80 | (colonne + 0x40 x ligne) */
        if (!commande((uint8_t)(0x80u | (c + 0x40u * l)))) {
            return ECHOUE;
        }
        curseur = i;
        return REUSSI;
    }
    if (!caractere(voulu[l][c])) {
        return ECHOUE;
    }
    montre[l][c] = voulu[l][c];
    curseur = (c == LCD_COLONNES - 1u) ? CURSEUR_INCONNU : i + 1u;  /* pas de retour à la ligne */
    return REUSSI;
}

void lcd_step(void)
{
    resultat_t r = (phase != LCD_PRET) ? init_etape() : image_etape();

    /* seules les transactions vers le pilote des caractères (0x3E) comptent
     * pour la panne du LCD (E12) ; le rétroéclairage (0x2D) est réessayé    */
    if (r == RIEN || !vers_lcd) {
        return;
    }
    if (r == REUSSI) {
        echecs = 0u;
        if (en_panne) {                 /* le module répond de nouveau : tout réécrire */
            en_panne = 0u;
            image_invalider();
        }
    } else {
        echecs++;
        en_panne = 1u;
        curseur = CURSEUR_INCONNU;
    }
}
