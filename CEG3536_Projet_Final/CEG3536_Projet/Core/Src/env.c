/* ---------------------------------------------------------------------------
 * env.c — capteur environnemental (CEG 3536, laboratoire 4, E7)
 *         — SQUELETTE À COMPLÉTER
 *
 * Repères (énoncé, 4.7 ; capteur BME680, À CONFIRMER dans la fiche technique
 * liée en annexe D du guide) :
 *   - premier octet d'un échange : bit 7 = 1 pour une lecture, 0 pour une
 *     écriture ; les 7 autres bits sont l'adresse du registre dans la page ;
 *   - deux pages, choisies par spi_mem_page (bit 4 du registre 0x73, accessible
 *     dans les deux pages) : page 0 = registres 0x80 à 0xFF, page 1 = registres
 *     0x00 à 0x7F. Changer de page seulement quand c'est nécessaire ;
 *   - identifiant : registre 0xD0 (page 0), valeur attendue 0x61 ;
 *   - coefficients : 25 octets à partir de 0x89 puis 16 octets à partir de
 *     0xE1 (page 0), à ranger dans cet ordre dans un tableau de 41 octets et à
 *     passer à bme680_coef_decoder ;
 *   - mesure forcée, sans capteur de gaz (page 1) : ctrl_hum (0x72) <- 0x01,
 *     ctrl_meas (0x74) <- 0x25 ; attendre que le bit new_data (bit 7) de 0x1D
 *     soit à 1 — quelques millisecondes, comptées en ticks, jamais en boucle
 *     d'attente ; lire en un seul échange les 8 registres 0x1F à 0x26 ;
 *   - conversion : bme680_brut_decoder puis bme680_temperature_c100 (d'abord :
 *     elle calcule t_fine), bme680_pression_pa, bme680_humidite_x1000 ; mettre
 *     à l'échelle de env_mesure_t (0,1 °C ; 0,1 % ; 0,1 hPa).
 * Une lecture de n registres est un échange de n + 1 octets : le premier
 * octet reçu est sans signification.
 * ------------------------------------------------------------------------- */
#include "lab4.h"
#include "spi.h"
#include "bme680_comp.h"
#include "env.h"

#define ENV_ID_ATTENDU      0x61u
#define ENV_ATTENTE_MAX_MS  50u     /* au-delà, la mesure est abandonnée       */

typedef enum {
    ENV_ABSENT,         /* identifiant incorrect : plus aucun échange          */
    ENV_REPOS,          /* attend la prochaine période                         */
    ENV_CONVERSION      /* mesure lancée, attend new_data                      */
} env_phase_t;

static env_phase_t   phase = ENV_ABSENT;
static bme680_coef_t coef;
static env_mesure_t  derniere;
static uint32_t      nouvelle, nb_mesures, t_phase;
static uint8_t       identifiant;

#define REG_STATUS      0x73u   /* spi_mem_page = bit 4 ; visible dans les deux pages */
#define REG_ID          0xD0u   /* page 0                                     */
#define REG_COEF1       0x89u   /* page 0, 25 octets                          */
#define REG_COEF2       0xE1u   /* page 0, 16 octets                          */
#define REG_MEAS_STATUS 0x1Du   /* page 1 ; new_data = bit 7                  */
#define REG_DONNEES     0x1Fu   /* page 1, 8 octets (0x1F à 0x26)             */
#define REG_CTRL_HUM    0x72u   /* page 1                                     */
#define REG_CTRL_MEAS   0x74u   /* page 1                                     */

/* choix de la page (0 : registres 0x80-0xFF ; 1 : registres 0x00-0x7F) */
static void page(uint8_t p)
{
    uint8_t d[2] = { (uint8_t)(REG_STATUS & 0x7Fu), (uint8_t)(p ? 0x10u : 0x00u) };
    spi_echange(d, 0, 2u);
}

/* lecture de n registres consécutifs (n <= 25) : bit 7 = 1, adresse sur 7 bits */
static void lire(uint8_t reg, uint8_t *d, uint32_t n)
{
    uint8_t e[26] = { (uint8_t)(0x80u | (reg & 0x7Fu)) };
    uint8_t r[26];
    spi_echange(e, r, n + 1u);
    for (uint32_t i = 0u; i < n; i++) {
        d[i] = r[i + 1u];               /* le premier octet reçu est ignoré   */
    }
}

static void ecrire(uint8_t reg, uint8_t valeur)
{
    uint8_t d[2] = { (uint8_t)(reg & 0x7Fu), valeur };     /* bit 7 = 0       */
    spi_echange(d, 0, 2u);
}

bool env_init(void)
{
    uint8_t brut[BME680_N_COEF];

    derniere.valide = 0u;
    nouvelle = nb_mesures = 0u;
    identifiant = 0u;
    phase = ENV_ABSENT;
    page(0u);
    lire(REG_ID, &identifiant, 1u);
    if (identifiant == ENV_ID_ATTENDU) {
        lire(REG_COEF1, &brut[0], 25u);
        lire(REG_COEF2, &brut[25], 16u);
        bme680_coef_decoder(brut, &coef);
        page(1u);                       /* les mesures sont toutes en page 1 */
        phase = ENV_REPOS;
        t_phase = ticks_ms;
    }
    return identifiant == ENV_ID_ATTENDU;
}

void env_step(void)
{
    uint8_t st, d[BME680_N_BRUT];
    uint32_t adc_p, adc_t, adc_h;

    switch (phase) {
    case ENV_REPOS:
        if ((ticks_ms - t_phase) >= ENV_PERIODE_MS) {
            t_phase = ticks_ms;
            ecrire(REG_CTRL_HUM, 0x01u);            /* humidité x1            */
            ecrire(REG_CTRL_MEAS, 0x25u);           /* T x1, P x1, mode forcé */
            phase = ENV_CONVERSION;
        }
        break;
    case ENV_CONVERSION:
        lire(REG_MEAS_STATUS, &st, 1u);
        if (st & 0x80u) {                           /* new_data               */
            lire(REG_DONNEES, d, BME680_N_BRUT);
            bme680_brut_decoder(d, &adc_p, &adc_t, &adc_h);
            int32_t t100 = bme680_temperature_c100(&coef, adc_t);   /* t_fine d'abord */
            derniere.t_c10 = (t100 >= 0) ? (t100 + 5) / 10 : (t100 - 5) / 10;
            derniere.p_hpa_x10 = (bme680_pression_pa(&coef, adc_p) + 5u) / 10u;
            derniere.h_x10 = (bme680_humidite_x1000(&coef, adc_h) + 50u) / 100u;
            derniere.valide = 1u;
            nouvelle = 1u;
            nb_mesures++;
            phase = ENV_REPOS;
        } else if ((ticks_ms - t_phase) >= ENV_ATTENTE_MAX_MS) {
            phase = ENV_REPOS;                      /* mesure abandonnée       */
        }
        break;
    case ENV_ABSENT:
    default:
        break;
    }
}

/* [FOURNI] */
bool env_mesure(env_mesure_t *m)
{
    if (!nouvelle) {
        return false;
    }
    nouvelle = 0u;
    m->t_c10 = derniere.t_c10;
    m->h_x10 = derniere.h_x10;
    m->p_hpa_x10 = derniere.p_hpa_x10;
    m->valide = derniere.valide;
    return true;
}

uint8_t  env_identifiant(void) { return identifiant; }
uint32_t env_nb_mesures(void)  { return nb_mesures; }
