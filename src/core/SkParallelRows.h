/*
 * xsdk: the rows of a large blit split across the Xbox 360's hardware threads.
 */
#ifndef SkParallelRows_DEFINED
#define SkParallelRows_DEFINED

#if defined(__XSDK__)
// Runs fn(ctx, y, h) over the rows [y, y + h) of a blit w pixels wide: in bands on Xenon's hardware threads when the
// blit is large enough to pay for the hand-off, the caller taking the first band, and inline otherwise (a small blit,
// or the workers busy with another caller's). Returns when every band is done. fn must only read shared state and
// write its own rows.
void SkXsdkParallelRows(int y, int h, int w, void (*fn)(void* ctx, int y, int h), void* ctx);

template <typename Fn>
inline void SkParallelRows(int y, int h, int w, Fn&& fn) {
    SkXsdkParallelRows(y, h, w, [](void* ctx, int y, int h) { (*static_cast<Fn*>(ctx))(y, h); }, &fn);
}
#else
template <typename Fn>
inline void SkParallelRows(int y, int h, int, Fn&& fn) {
    fn(y, h);
}
#endif

#endif
