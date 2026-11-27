/* ---------------------------------------------------------------------------
 * spi.c — pilote SPI1 maître au niveau des registres (CMSIS, sans HAL)
 *         (CEG 3536, laboratoire 4, E7) — SQUELETTE À COMPLÉTER
 *
 * Séquence (RM0438, section SPI ; énoncé 4.7) :
 *   1. horloges : RCC_AHB2ENR (GPIOAEN, GPIODEN), RCC_APB2ENR (SPI1EN) ;
 *   2. PA5, PA6, PA7 : MODER = 10, AFRL champs 5, 6 et 7 = 5 (AF5) ;
 *      PD14 : niveau haut (BSRR) PUIS sortie (MODER = 01), pour ne jamais
 *      sélectionner le capteur par accident ;
 *   3. CR1 = MSTR | SSM | SSI | BR = 001 (PCLK2 / 4 = 1 MHz), CPOL = CPHA = 0 ;
 *   4. CR2 = DS = 0111 (8 bits) | FRXTH (RXNE dès un octet reçu) ;
 *   5. CR1 |= SPE.
 * Échange d'un octet : attendre SR.TXE, écrire l'octet dans DR par un accès de
 * 8 bits (*(volatile uint8_t *)&SPI1->DR), attendre SR.RXNE, lire DR de la
 * même façon. PD14 passe à 0 avant le premier octet et revient à 1 après le
 * dernier, une fois SR.BSY retombé.
 * Attentes : bornées (compteur de boucle ou ticks_ms) — un SPI mal configuré
 * ne doit pas bloquer la boucle principale.
 * Vérification au débogueur : SPI1->CR1, CR2, SR ; GPIOD->ODR bit 14 ; octet
 * reçu en lisant l'identifiant du capteur (env.c).
 * ------------------------------------------------------------------------- */
#include "stm32l552xx.h"
#include "lab4.h"
#include "spi.h"
#include <stdbool.h>

#define SPI_ATTENTE_MAX  2000u   /* tours de boucle : ~1 ms, bien plus qu'un octet (8 µs) */
#define CS_BROCHE        14u

void spi_init(void)
{
    /* 1. horloges */
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOAEN | RCC_AHB2ENR_GPIODEN;
    RCC->APB2ENR |= RCC_APB2ENR_SPI1EN;
    (void)RCC->APB2ENR;

    /* 2. PA5 (SCK), PA6 (MISO), PA7 (MOSI) en AF5 ; PD14 (CS) haut PUIS sortie */
    GPIOA->MODER = (GPIOA->MODER & ~(GPIO_MODER_MODE5 | GPIO_MODER_MODE6 | GPIO_MODER_MODE7))
                 | GPIO_MODER_MODE5_1 | GPIO_MODER_MODE6_1 | GPIO_MODER_MODE7_1;
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~(GPIO_AFRL_AFSEL5 | GPIO_AFRL_AFSEL6 | GPIO_AFRL_AFSEL7))
                  | (5u << GPIO_AFRL_AFSEL5_Pos) | (5u << GPIO_AFRL_AFSEL6_Pos)
                  | (5u << GPIO_AFRL_AFSEL7_Pos);
    GPIOD->BSRR = 1u << CS_BROCHE;                  /* capteur désélectionné   */
    GPIOD->MODER = (GPIOD->MODER & ~GPIO_MODER_MODE14) | GPIO_MODER_MODE14_0;

    /* 3. maître, NSS logiciel, PCLK2 / 4 = 1 MHz, mode 0 (CPOL = CPHA = 0) */
    SPI1->CR1 = SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_SSI | SPI_CR1_BR_0;
    /* 4. trames de 8 bits ; RXNE dès qu'un octet est reçu */
    SPI1->CR2 = SPI_CR2_DS_0 | SPI_CR2_DS_1 | SPI_CR2_DS_2 | SPI_CR2_FRXTH;
    /* 5. activation */
    SPI1->CR1 |= SPI_CR1_SPE;
}

/* attente bornée d'un drapeau de SR (à 1 si niveau = 1, à 0 sinon) */
static bool attendre(uint32_t masque, uint32_t niveau)
{
    for (uint32_t i = 0u; i < SPI_ATTENTE_MAX; i++) {
        if (((SPI1->SR & masque) != 0u) == (niveau != 0u)) {
            return true;
        }
    }
    return false;
}

void spi_echange(const uint8_t *emis, uint8_t *recus, uint32_t n)
{
    volatile uint8_t *dr8 = (volatile uint8_t *)&SPI1->DR;   /* accès 8 bits */

    while (SPI1->SR & SPI_SR_RXNE) {                /* vide un reste éventuel  */
        (void)*dr8;
    }
    GPIOD->BSRR = 1u << (CS_BROCHE + 16u);          /* CS = 0 : sélection      */
    for (uint32_t i = 0u; i < n; i++) {
        uint8_t r = 0u;
        if (attendre(SPI_SR_TXE, 1u)) {
            *dr8 = (emis != 0) ? emis[i] : 0x00u;
            if (attendre(SPI_SR_RXNE, 1u)) {
                r = *dr8;
            }
        }
        if (recus != 0) {
            recus[i] = r;
        }
    }
    (void)attendre(SPI_SR_BSY, 0u);                 /* dernier octet parti     */
    GPIOD->BSRR = 1u << CS_BROCHE;                  /* CS = 1                  */
}
