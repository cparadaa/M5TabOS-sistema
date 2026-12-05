#pragma once
// PONTO UNICO DE LIGACAO ENTRE O KERNEL E O HAL.
// O HAL nao conhece o kernel: onde precisa de uma decisao dele, tem uma porta
// (funcao guardada). Esta funcao liga todas as portas de uma vez, no boot.

// Chamar no comeco do app_main, antes de qualquer tarefa ou uso de
// camera/Grove/sono do C6.
void sistema_ligar_hal(void);
