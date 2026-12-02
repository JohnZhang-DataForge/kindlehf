#include <fbink.h>
#include <string.h>

int fbink_open(void) { return 0; }
int fbink_close(int fbfd) { (void)fbfd; return 0; }
int fbink_init(int fbfd, const FBInkConfig *cfg) {
    (void)fbfd; (void)cfg; return 0;
}
void fbink_get_state(const FBInkConfig *cfg, FBInkState *state) {
    (void)cfg;
    memset(state, 0, sizeof(*state));
    state->view_width = 600;
    state->view_height = 800;
    state->screen_width = 600;
    state->screen_height = 800;
    state->bpp = 8;
}
int fbink_refresh(int fbfd, uint32_t top, uint32_t left,
                  uint32_t width, uint32_t height, const FBInkConfig *cfg) {
    (void)fbfd; (void)top; (void)left; (void)width; (void)height; (void)cfg;
    return 0;
}
int fbink_wait_for_complete(int fbfd, uint32_t marker) {
    (void)fbfd; (void)marker; return 0;
}
int fbink_cls(int fbfd, const FBInkConfig *cfg, const FBInkRect *rect, bool no_rota) {
    (void)fbfd; (void)cfg; (void)rect; (void)no_rota; return 0;
}
