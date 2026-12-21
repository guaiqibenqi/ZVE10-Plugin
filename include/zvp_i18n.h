#ifndef ZVP_I18N_H
#define ZVP_I18N_H

#if (defined(ZVP_LANG_EN) + defined(ZVP_LANG_VI) + defined(ZVP_LANG_JA) + defined(ZVP_LANG_TH) + defined(ZVP_LANG_ID)) > 1
#error "Select a single UI language"
#elif defined(ZVP_LANG_VI)
#define ZVP_TR(zh, en, vi, ja, th, id) (vi)
#elif defined(ZVP_LANG_JA)
#define ZVP_TR(zh, en, vi, ja, th, id) (ja)
#elif defined(ZVP_LANG_TH)
#define ZVP_TR(zh, en, vi, ja, th, id) (th)
#elif defined(ZVP_LANG_ID)
#define ZVP_TR(zh, en, vi, ja, th, id) (id)
#elif defined(ZVP_LANG_EN)
#define ZVP_TR(zh, en, vi, ja, th, id) (en)
#else
#define ZVP_TR(zh, en, vi, ja, th, id) (zh)
#endif

#endif /* ZVP_I18N_H */
