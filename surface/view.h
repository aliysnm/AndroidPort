#ifndef VIEW_H
#define VIEW_H

typedef struct {
    float scale;
    float left;
    float top;
} View;

static inline View view_fit(int client_width, int client_height, int logical_width, int logical_height)
{
    View view;
    float horizontal = (float) client_width / logical_width;
    float vertical = (float) client_height / logical_height;
    view.scale = horizontal < vertical ? horizontal : vertical;
    view.left = (float) (int) ((client_width - logical_width * view.scale) / 2);
    view.top = (float) (int) ((client_height - logical_height * view.scale) / 2);
    return view;
}

#endif
