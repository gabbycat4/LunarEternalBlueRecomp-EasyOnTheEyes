/* Battle fast-forward (wishlist 2): sped-up sound. Main thread only. */
#ifndef LUNAR_FF_H
#define LUNAR_FF_H
/* While on, every finished frame of sound pushed to the DRC bridge is collected
 * instead of played; lunar_ff_audio_commit() squeezes the collected frames into ONE
 * frame of sound (averaged groups of k samples): k x tempo and pitch. Turning it
 * off commits what is still collected. */
void lunar_ff_audio_accumulate(int on);
void lunar_ff_audio_commit(void);
void lunar_ff_report(void);
#endif
