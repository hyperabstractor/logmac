// Standalone Windows test. Run from an interactive desktop for --shell.
// No LogMac data, sockets or other applications are involved.
#include "../native/tray.c"
#include <assert.h>

static void render(int scale) {
    dpi = scale;
    int w = pixels(TP_W), h = pixels(TP_H);
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO info;
    tp_header(&info, w, h);
    void *data;
    HBITMAP bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, NULL, 0);
    assert(bmp != NULL);
    HGDIOBJ old = SelectObject(dc, bmp);
    TrayView v = {.name=L"Test PC", .chip=L"Ryzen 9 3900X", .address=L"192.0.2.10:47474",
        .cpu=23, .mem_used=18342899712ULL, .mem_total=34359738368ULL,
        .disk_used=216431947776ULL, .disk_total=1024123456789ULL, .online=1, .paired=1};
    tray_paint(dc, dpi, &v, 0, 0);
    GdiFlush();
    char file[32];
    sprintf_s(file, sizeof file, "stats-%d.bmp", dpi);
    FILE *fp;
    assert(!fopen_s(&fp, file, "wb"));
    DWORD pos = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    BITMAPFILEHEADER header = {.bfType=0x4d42, .bfOffBits=pos, .bfSize=pos + w*h*4};
    fwrite(&header, sizeof header, 1, fp);
    fwrite(&info.bmiHeader, sizeof info.bmiHeader, 1, fp);
    fwrite(data, w*h*4, 1, fp);
    fclose(fp);
    v.pairing = 1;
    v.cpu = -1;
    v.disk_total = 0;
    tray_paint(dc, dpi, &v, 2, 1);
    assert(hit_test((POINT){pixels(40), pixels(309)}) == 1);
    assert(hit_test((POINT){pixels(216), pixels(339)}) == 2);
    assert(!hit_test((POINT){pixels(192), pixels(340)}));
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    HICON mark = tray_icon(pixels(16));
    assert(mark);
    DestroyIcon(mark);
}

static void shell_test(void) {
    FILE *out;
    assert(!fopen_s(&out, "shell.log", "w"));
    setvbuf(out, NULL, _IONBF, 0);
    assert(!lm_tray_start((uint8_t*)"Test",4,(uint8_t*)"CPU",3,(uint8_t*)"localhost",9));
    NOTIFYICONIDENTIFIER id = { .cbSize=sizeof id, .hWnd=panel, .uID=ICON_ID };
    RECT r;
    HRESULT hr = Shell_NotifyIconGetRect(&id, &r);
    fprintf(out,"Shell icon rect: %ld %ld %ld %ld, hr=%lx\n",r.left,r.top,r.right,r.bottom,(long)hr);
    assert(SUCCEEDED(hr));
    lm_tray_begin(15.5, 5, 10, 30, 120);
    lm_tray_device((uint8_t*)"iPhone", 6, 1);
    lm_tray_publish(4, 0, NULL, 0, NULL, 0);
    // Invoke our own window procedure in the test program, including shell callbacks.
    SendMessageW(panel, REFRESH, 0, 0);
    assert(shown.panel.online == 1 && shown.panel.paired == 1 && shown.panel.cpu == 15.5);
    SendMessageW(panel, TRAY_EVENT, 0, MAKELPARAM(NIN_SELECT, ICON_ID));
    assert(IsWindowVisible(panel));
    fprintf(out, "Popover visible, CPU %.1f and %d online\n",shown.panel.cpu,shown.panel.online);
    LPARAM pair = MAKELPARAM(pixels(250), pixels(323));
    SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON, pair);
    SendMessageW(panel, WM_LBUTTONUP, 0, pair);
    uint8_t cmd[100] = {0};
    assert(lm_tray_command(4, cmd, sizeof cmd) == 1 && cmd[0] == 'p');
    lm_tray_publish(5, 1, NULL, 0, NULL, 0);
    SendMessageW(panel, REFRESH, 0, 0);
    send_action(4, "allow", 1);
    assert(lm_tray_command(5, cmd, sizeof cmd) < 0);
    send_action(5, "stop", 0);
    assert(lm_tray_command(5, cmd, sizeof cmd) == 4 && !memcmp(cmd, "stop", 4));
    SendMessageW(panel, WM_KEYDOWN, VK_ESCAPE, 0);
    assert(!IsWindowVisible(panel));
    SendMessageW(panel, taskbar_created, 0, 0);
    lm_tray_stop();
    assert(!IsWindow(panel));
    fprintf(out, "PASS: tray, panel, actions, stale command, escape, clean shutdown\n");
    fclose(out);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--shell")) shell_test();
    else {
        lm_tray_begin(0, 0, 0, 0, 0);
        lm_tray_device((uint8_t*)"Phone", 5, DEVICE_CAN_QUIT);
        assert(building.panel.online == 0 && building.devices[0].state == DEVICE_CAN_QUIT);
        lm_tray_device((uint8_t*)"Tablet", 6, DEVICE_ONLINE | DEVICE_CAN_QUIT);
        assert(building.panel.online == 1 && building.panel.paired == 2);
        // Each permission has its own bit, and the longest command fits the handoff buffer.
        lm_tray_device((uint8_t*)"Laptop", 6, DEVICE_CAN_POWER);
        assert(building.panel.online == 1 && building.devices[2].state == DEVICE_CAN_POWER);
        assert(!(building.devices[1].state & DEVICE_CAN_POWER) && !(building.devices[2].state & DEVICE_CAN_QUIT));
        uint8_t cmd[64] = {0};
        handoff.revision = 7;
        send_action(7, "allow-power", MAX_DEVICES);
        assert(lm_tray_command(7, cmd, sizeof cmd) == 15 && !memcmp(cmd, "allow-power 256", 15));
        render(96); render(144); render(192);
    }
    return 0;
}
