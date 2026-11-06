/*
fracas-obs
Copyright (C) 2026 FLRNCE

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

// Analyse du son en direct, causale : rien ne dépend de l'avenir. Version temps réel de l'analyse hors ligne
// du set (reference/analyse_audio2.py) : mêmes mesures, mais les seuils « sur tout le morceau » deviennent
// des seuils glissants (quantiles sur les dernières minutes). Sans dépendance à OBS : testable sur un fichier.

#pragma once

#include <stddef.h>
#include <stdint.h>

#define ANALYSE_FPS 60      // cadence d'analyse, indépendante de la cadence vidéo d'OBS
#define ANALYSE_ONDE 512    // points de la forme d'onde

#ifdef __cplusplus
extern "C" {
#endif

struct analyse_trame {
	// mêmes indices que feat[] de l'analyse hors ligne
	float basse, basmed, med, aigu, vol;               // 0..1,5 environ
	float kick, snare, hat;                            // enveloppes 0..1 (montent sur un coup, retombent)
	float act;                                         // activité musicale 0..1
	float drop;                                        // enveloppe longue après un drop
	float sil;                                         // silence / respiration 0..1
	float volc;                                        // volume court terme
	uint8_t coup_kick, coup_snare, coup_hat, est_drop; // 1 sur la trame exacte de l'événement
	uint32_t n_kick, n_snare, n_hat, n_drop;           // compteurs cumulés (pour qui lit moins souvent)
	uint64_t indice;                                   // numéro de trame depuis le début
	float onde[ANALYSE_ONDE];                          // forme d'onde récente, -1..1 environ
};

typedef void (*analyse_rappel_t)(void *param, const struct analyse_trame *t);

struct analyse;

struct analyse *analyse_creer(uint32_t frequence, analyse_rappel_t rappel, void *param);
void analyse_detruire(struct analyse *a);
// Échantillons mono (-1..1). Appelle le rappel à chaque nouvelle trame d'analyse (60 par seconde de son).
void analyse_pousser(struct analyse *a, const float *mono, size_t n);

#ifdef __cplusplus
}
#endif
