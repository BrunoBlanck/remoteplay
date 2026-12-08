#pragma once

// Notebook hibrido: a Desktop Duplication so funciona se o processo rodar com
// preferencia "economia de energia" (a tela fica exposta na GPU integrada).
// Grava essa preferencia para este exe (HKCU, igual a Configuracoes > Video >
// Graficos do Windows) e reinicia o processo com os mesmos argumentos.
// Retorna o codigo de saida do novo processo, ou -1 se ja foi tentado/falhou.
int hybrid_relaunch_power_saving(void);
