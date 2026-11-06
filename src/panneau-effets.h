/*
Fracas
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

#pragma once

#include <obs-module.h>

#ifdef __cplusplus
extern "C" {
#endif

// côté filtre : la liste des effets et les réglages de chacun
int fracas_nb_effets(void);
const char *fracas_cle_effet(int e);
obs_properties_t *fracas_bloc_effet(int e);

// côté fenêtre : ouvre la liste des effets de ce filtre, ou la ramène devant si elle est déjà ouverte
void fracas_panneau_ouvrir(obs_source_t *filtre);

// le texte du bouton « Liste des effets » de ce filtre, à libérer avec bfree : la liste viendra prendre sa place
char *fracas_panneau_texte_bouton(obs_source_t *filtre);

// à appeler quand le plugin se charge, puis quand il se décharge
void fracas_panneau_debut(void);
void fracas_panneau_fin(void);

#ifdef __cplusplus
}
#endif
