#ifndef LOTTUP_TELEGRAM_H_
#define LOTTUP_TELEGRAM_H_

#include <stdbool.h>
#include <stddef.h>

typedef struct GlobalState GlobalState;

// Lottup AxeOS: answers commands typed in the Telegram chat the alerts go to
// (/status, /summary, /pause Bitaxe1, ...). Off until switched on.
//
// There is no server between the miners and Telegram, and all miners of one
// home share one bot. So every miner looks at the newest message of the chat
// every fifteen seconds or so, without taking it away from the others, and answers
// for itself. A command that changes something needs the miner's name or "all".

#define LOTTUP_KEY_TG_COMMANDS "al_tg_cmds"

void lottup_telegram_start(GlobalState * global_state);

// Splits "/Status@my_bot  Bitaxe1 " into "status" and "Bitaxe1". False if the
// text isn't a command.
bool lottup_telegram_parse(const char * text, char * command, size_t command_len, char * target, size_t target_len);

#endif /* LOTTUP_TELEGRAM_H_ */
