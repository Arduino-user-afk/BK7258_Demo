/*
 * 端侧 TTS 模型资源（只读，放在 AP Flash，通过 XIP 直接读取）。
 * 文件来自 ltvox-esp32c3-main/models：
 *   acoustic.shared 867820 B / vocoder16.bin 135792 B / speech16.lex 1278993 B
 *   01.spk ~ 03.spk 各 12784 B
 */
.section .rodata.tts_assets, "a", %progbits
.balign 64
.global ch8_acoustic, ch8_acoustic_end
ch8_acoustic:
.incbin "/home/nihao/shizhanpai_bk7258/bk_avdk_smp/demo/Local_TTS/ap/tts/models/u16/acoustic.shared"
ch8_acoustic_end:
.if (ch8_acoustic_end - ch8_acoustic) != 867820
.error "Unexpected acoustic size"
.endif

.balign 64
.global ch8_vocoder, ch8_vocoder_end
ch8_vocoder:
.incbin "/home/nihao/shizhanpai_bk7258/bk_avdk_smp/demo/Local_TTS/ap/tts/models/u16/vocoder16.bin"
ch8_vocoder_end:
.if (ch8_vocoder_end - ch8_vocoder) != 135792
.error "Unexpected vocoder size"
.endif

.balign 64
.global ch8_lex, ch8_lex_end
ch8_lex:
.incbin "/home/nihao/shizhanpai_bk7258/bk_avdk_smp/demo/Local_TTS/ap/tts/models/speech16.lex"
ch8_lex_end:
.if (ch8_lex_end - ch8_lex) != 1278993
.error "Unexpected lex size"
.endif

.balign 16
.global ch8_speaker01, ch8_speaker02, ch8_speaker03
ch8_speaker01:
.incbin "/home/nihao/shizhanpai_bk7258/bk_avdk_smp/demo/Local_TTS/ap/tts/models/u16/01.spk"
ch8_speaker02:
.incbin "/home/nihao/shizhanpai_bk7258/bk_avdk_smp/demo/Local_TTS/ap/tts/models/u16/02.spk"
ch8_speaker03:
.incbin "/home/nihao/shizhanpai_bk7258/bk_avdk_smp/demo/Local_TTS/ap/tts/models/u16/03.spk"
.if (ch8_speaker02 - ch8_speaker01) != 12784 || (ch8_speaker03 - ch8_speaker02) != 12784 || (. - ch8_speaker03) != 12784
.error "Unexpected speaker size"
.endif
