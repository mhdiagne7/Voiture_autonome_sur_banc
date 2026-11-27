/* ---------------------------------------------------------------------------
 * i2c.c — pilote I2C2 maître au niveau des registres (CMSIS, sans HAL)
 *         (CEG 3536, laboratoire 4, E1) — SQUELETTE À COMPLÉTER
 *
 * Séquence (RM0438, section I2C ; énoncé 4.7) :
 *   1. horloges GPIOF (AHB2) et I2C2 (APB1) ; PF0 et PF1 en fonction
 *      alternative AF4, drain ouvert                                  [FOURNI]
 *   2. horloge noyau = PCLK1 = 4 MHz (RCC_CCIPR1.I2C2SEL = 00)        [FOURNI]
 *   3. I2C2 désactivé (CR1.PE = 0), TIMINGR pour 100 kHz, puis CR1 |= PE.
 *      À 4 MHz : PRESC = 0 (pas de 250 ns), SCLL = 0x13 (5 µs), SCLH = 0x0F
 *      (4 µs), SDADEL = 2, SCLDEL = 4. Calcul à refaire et à justifier.
 * Écriture de n octets :
 *   CR2 = (adr7 << 1) | (n << I2C_CR2_NBYTES_Pos) | I2C_CR2_AUTOEND | I2C_CR2_START
 *   (RD_WRN = 0) ; pour chaque octet : attendre ISR.TXIS (ou NACKF), écrire
 *   TXDR ; attendre ISR.STOPF ; ICR = STOPCF.
 * Lecture de n octets : même séquence avec I2C_CR2_RD_WRN ; attendre ISR.RXNE,
 *   lire RXDR.
 * Écriture puis lecture : première phase SANS AUTOEND, attendre ISR.TC, puis
 *   nouveau START en lecture AVEC AUTOEND (redémarrage, pas d'arrêt entre les
 *   deux phases).
 * Erreurs : NACKF -> ICR = NACKCF, attendre STOPF, ICR = STOPCF, I2C_NACK ;
 *   BERR ou ARLO -> ICR = BERRCF | ARLOCF, I2C_BUS ; échéance -> I2C_DELAI.
 *   Après une échéance, remettre le périphérique dans un état connu
 *   (CR1.PE = 0 puis 1) pour ne jamais laisser le bus occupé.
 * Chaque attente compare ticks_ms à une échéance (I2C_DELAI_MS).
 * Vérification au débogueur : GPIOF->IDR bits 0 et 1 à 1 au repos ; I2C2->ISR
 * après une transaction (TXE = 1, BUSY = 0) ; I2C2->CR2 au moment d'un échec.
 * ------------------------------------------------------------------------- */
#include "stm32l552xx.h"
#include "lab4.h"
#include "i2c.h"

static uint32_t erreurs, transactions;
static uint32_t absent_actif, absent_adr, absent_debut, absent_duree;

void i2c_init(void)
{
    /* 1. horloges et broches [FOURNI] */
    RCC->AHB2ENR  |= RCC_AHB2ENR_GPIOFEN;
    RCC->APB1ENR1 |= RCC_APB1ENR1_I2C2EN;
    (void)RCC->APB1ENR1;
    GPIOF->OTYPER |= GPIO_OTYPER_OT0 | GPIO_OTYPER_OT1;            /* drain ouvert */
    GPIOF->PUPDR  &= ~(GPIO_PUPDR_PUPD0 | GPIO_PUPDR_PUPD1);       /* tirage externe */
    GPIOF->AFR[0]  = (GPIOF->AFR[0] & ~(GPIO_AFRL_AFSEL0 | GPIO_AFRL_AFSEL1))
                   | (4u << GPIO_AFRL_AFSEL0_Pos) | (4u << GPIO_AFRL_AFSEL1_Pos);
    GPIOF->MODER   = (GPIOF->MODER & ~(GPIO_MODER_MODE0 | GPIO_MODER_MODE1))
                   | GPIO_MODER_MODE0_1 | GPIO_MODER_MODE1_1;      /* 10 = AF       */

    /* 2. horloge noyau [FOURNI] */
    RCC->CCIPR1 &= ~RCC_CCIPR1_I2C2SEL;                            /* 00 = PCLK1    */

    /* 3. TIMINGR et activation. PCLK1 = 4 MHz :
     *    PRESC  = 0    -> pas tPRESC = (0 + 1) / 4 MHz = 250 ns
     *    SCLL   = 0x13 -> (19 + 1) x 250 ns = 5,0 µs  (>= 4,7 µs, mode standard)
     *    SCLH   = 0x0F -> (15 + 1) x 250 ns = 4,0 µs  (>= 4,0 µs)
     *    SDADEL = 2    -> 2 x 250 ns = 0,5 µs          (<= 3,45 µs)
     *    SCLDEL = 4    -> (4 + 1) x 250 ns = 1,25 µs   (>= 250 ns)
     *    période = 9 µs + délais de synchronisation (~1 µs) = ~10 µs, soit
     *    un peu moins de 100 kHz (exigé : 90 à 100 kHz).                     */
    I2C2->CR1 &= ~I2C_CR1_PE;
    I2C2->TIMINGR = (0u   << I2C_TIMINGR_PRESC_Pos)
                  | (4u   << I2C_TIMINGR_SCLDEL_Pos)
                  | (2u   << I2C_TIMINGR_SDADEL_Pos)
                  | (0x0Fu << I2C_TIMINGR_SCLH_Pos)
                  | (0x13u << I2C_TIMINGR_SCLL_Pos);       /* = 0x00420F13 */
    I2C2->CR1 |= I2C_CR1_PE;

    erreurs = transactions = 0u;
    absent_actif = 0u;
}

/* [FOURNI] essai E12 : module simulé absent pendant duree_ms */
void i2c_simuler_absence(uint8_t adr7, uint32_t duree_ms)
{
    absent_adr = adr7;
    absent_debut = ticks_ms;
    absent_duree = duree_ms;
    absent_actif = 1u;
}

static bool absence_simulee(uint8_t adr7)
{
    if (absent_actif && (ticks_ms - absent_debut) >= absent_duree) {
        absent_actif = 0u;
    }
    return absent_actif && adr7 == absent_adr;
}

/* [FOURNI] toute opération en échec passe par ici */
static i2c_statut_t echec(i2c_statut_t statut)
{
    erreurs++;
    return statut;
}

/* Remet I2C2 dans un état connu : CR1.PE = 0 vide les drapeaux et libère
 * les lignes, puis PE = 1. RM0438 : PE doit rester à 0 au moins trois cycles
 * d'APB, d'où les relectures.                                                */
static void reinitialiser(void)
{
    I2C2->CR1 &= ~I2C_CR1_PE;
    (void)I2C2->CR1;
    (void)I2C2->CR1;
    (void)I2C2->CR1;
    I2C2->CR1 |= I2C_CR1_PE;
}

/* Attend que l'un des bits de drapeau soit à 1 dans ISR, en surveillant les
 * erreurs et l'échéance (I2C_DELAI_MS comptées depuis debut).                 */
static i2c_statut_t attendre(uint32_t drapeau, uint32_t debut)
{
    for (;;) {
        uint32_t isr = I2C2->ISR;
        if (isr & I2C_ISR_NACKF) {
            return I2C_NACK;
        }
        if (isr & (I2C_ISR_BERR | I2C_ISR_ARLO)) {
            return I2C_BUS;
        }
        if (isr & drapeau) {
            return I2C_OK;
        }
        if ((ticks_ms - debut) > I2C_DELAI_MS) {
            return I2C_DELAI;
        }
    }
}

/* Fin d'une transaction en erreur : efface les drapeaux et laisse le bus libre.
 * Après un NACK, le contrôleur envoie lui-même le STOP : on l'attend.         */
static i2c_statut_t terminer_erreur(i2c_statut_t statut)
{
    if (statut == I2C_NACK) {
        uint32_t debut = ticks_ms;
        I2C2->ICR = I2C_ICR_NACKCF;
        while ((I2C2->ISR & I2C_ISR_STOPF) == 0u) {
            if ((ticks_ms - debut) > I2C_DELAI_MS) {
                reinitialiser();
                return echec(statut);
            }
        }
        I2C2->ICR = I2C_ICR_STOPCF;
    } else {
        I2C2->ICR = I2C_ICR_BERRCF | I2C_ICR_ARLOCF | I2C_ICR_NACKCF | I2C_ICR_STOPCF;
        reinitialiser();
    }
    I2C2->ISR = I2C_ISR_TXE;            /* vide TXDR si un octet y est resté  */
    return echec(statut);
}

/* Le bus doit être libre avant un START. */
static i2c_statut_t bus_libre(uint32_t debut)
{
    while (I2C2->ISR & I2C_ISR_BUSY) {
        if ((ticks_ms - debut) > I2C_DELAI_MS) {
            return I2C_DELAI;
        }
    }
    return I2C_OK;
}

/* Fin normale : attente du STOP généré par AUTOEND, puis effacement. */
static i2c_statut_t terminer_ok(uint32_t debut)
{
    i2c_statut_t s = attendre(I2C_ISR_STOPF, debut);
    if (s != I2C_OK) {
        return terminer_erreur(s);
    }
    I2C2->ICR = I2C_ICR_STOPCF;
    return I2C_OK;
}

static i2c_statut_t ecrire_brut(uint8_t adr7, const uint8_t *d, uint32_t n)
{
    uint32_t debut = ticks_ms;
    i2c_statut_t s;

    transactions++;
    if (absence_simulee(adr7)) {
        return echec(I2C_NACK);
    }
    if ((s = bus_libre(debut)) != I2C_OK) {
        return terminer_erreur(s);
    }
    /* n = 0 : adresse seule (balayage) ; AUTOEND envoie le STOP aussitôt */
    I2C2->CR2 = ((uint32_t)adr7 << 1)
              | (n << I2C_CR2_NBYTES_Pos)
              | I2C_CR2_AUTOEND | I2C_CR2_START;      /* RD_WRN = 0 : écriture */
    for (uint32_t i = 0u; i < n; i++) {
        if ((s = attendre(I2C_ISR_TXIS, debut)) != I2C_OK) {
            return terminer_erreur(s);
        }
        I2C2->TXDR = d[i];
    }
    return terminer_ok(debut);
}

static i2c_statut_t lire_brut(uint8_t adr7, uint8_t *d, uint32_t n)
{
    uint32_t debut = ticks_ms;
    i2c_statut_t s;

    transactions++;
    if (absence_simulee(adr7)) {
        return echec(I2C_NACK);
    }
    if ((s = bus_libre(debut)) != I2C_OK) {
        return terminer_erreur(s);
    }
    I2C2->CR2 = ((uint32_t)adr7 << 1)
              | (n << I2C_CR2_NBYTES_Pos)
              | I2C_CR2_RD_WRN | I2C_CR2_AUTOEND | I2C_CR2_START;
    for (uint32_t i = 0u; i < n; i++) {
        if ((s = attendre(I2C_ISR_RXNE, debut)) != I2C_OK) {
            return terminer_erreur(s);
        }
        d[i] = (uint8_t)I2C2->RXDR;
    }
    return terminer_ok(debut);
}

static i2c_statut_t ecrire_lire_brut(uint8_t adr7, const uint8_t *e, uint32_t ne,
                             uint8_t *l, uint32_t nl)
{
    uint32_t debut = ticks_ms;
    i2c_statut_t s;

    transactions++;
    if (absence_simulee(adr7)) {
        return echec(I2C_NACK);
    }
    if ((s = bus_libre(debut)) != I2C_OK) {
        return terminer_erreur(s);
    }
    /* phase 1 : écriture SANS AUTOEND (pas de STOP), puis attente de TC */
    I2C2->CR2 = ((uint32_t)adr7 << 1)
              | (ne << I2C_CR2_NBYTES_Pos)
              | I2C_CR2_START;
    for (uint32_t i = 0u; i < ne; i++) {
        if ((s = attendre(I2C_ISR_TXIS, debut)) != I2C_OK) {
            return terminer_erreur(s);
        }
        I2C2->TXDR = e[i];
    }
    if ((s = attendre(I2C_ISR_TC, debut)) != I2C_OK) {
        return terminer_erreur(s);
    }
    /* phase 2 : redémarrage (nouveau START) en lecture, AVEC AUTOEND */
    I2C2->CR2 = ((uint32_t)adr7 << 1)
              | (nl << I2C_CR2_NBYTES_Pos)
              | I2C_CR2_RD_WRN | I2C_CR2_AUTOEND | I2C_CR2_START;
    for (uint32_t i = 0u; i < nl; i++) {
        if ((s = attendre(I2C_ISR_RXNE, debut)) != I2C_OK) {
            return terminer_erreur(s);
        }
        l[i] = (uint8_t)I2C2->RXDR;
    }
    return terminer_ok(debut);
}

/* E12 : erreurs CONSÉCUTIVES par module. Seuls les cinq modules connus sont
 * suivis ; une opération réussie remet le compteur du module à zéro.       */
static const uint8_t modules[5] = { I2C_ADR_RVB, I2C_ADR_DEL, I2C_ADR_COMMUT,
                                    I2C_ADR_LCD, I2C_ADR_TOUCHPAD };
static uint8_t consecutives[5];

static i2c_statut_t suivre(uint8_t adr7, i2c_statut_t s)
{
    for (uint32_t i = 0u; i < 5u; i++) {
        if (modules[i] == adr7) {
            if (s == I2C_OK) {
                consecutives[i] = 0u;
            } else if (consecutives[i] < 255u) {
                consecutives[i]++;
            }
        }
    }
    return s;
}

i2c_statut_t i2c_ecrire(uint8_t adr7, const uint8_t *d, uint32_t n)
{
    return suivre(adr7, ecrire_brut(adr7, d, n));
}

i2c_statut_t i2c_lire(uint8_t adr7, uint8_t *d, uint32_t n)
{
    return suivre(adr7, lire_brut(adr7, d, n));
}

i2c_statut_t i2c_ecrire_lire(uint8_t adr7, const uint8_t *e, uint32_t ne,
                             uint8_t *l, uint32_t nl)
{
    return suivre(adr7, ecrire_lire_brut(adr7, e, ne, l, nl));
}

uint8_t i2c_module_muet(void)
{
    for (uint32_t i = 0u; i < 5u; i++) {
        if (consecutives[i] >= I2C_ERREURS_DEFAUT) {
            return modules[i];
        }
    }
    return 0u;
}

/* [FOURNI] balayage : une écriture de zéro octet par adresse. Les NACK du
 * balayage ne sont pas des erreurs : les compteurs sont restaurés.           */
uint32_t i2c_scan(uint8_t *adresses, uint32_t max)
{
    uint32_t trouvees = 0u;
    uint32_t e = erreurs, t = transactions;

    for (uint8_t a = 0x08u; a <= 0x77u; a++) {
        if (i2c_ecrire(a, (const uint8_t *)0, 0u) == I2C_OK) {
            if (trouvees < max) {
                adresses[trouvees] = a;
            }
            trouvees++;
        }
    }
    erreurs = e;
    transactions = t;
    return trouvees;
}

/* Sonde une seule adresse (écriture de zéro octet), sans compter d'erreur ni
 * de transaction : permet un balayage réparti, une adresse par tick (E11).   */
bool i2c_sonder(uint8_t adr7)
{
    uint32_t e = erreurs, t = transactions;
    bool present = (i2c_ecrire(adr7, (const uint8_t *)0, 0u) == I2C_OK);

    erreurs = e;
    transactions = t;
    return present;
}

uint32_t i2c_erreurs(void)      { return erreurs; }
uint32_t i2c_transactions(void) { return transactions; }
