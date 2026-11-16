/*
 * Host test for wcfg_redirect_url_build() -- the Improv redirect URL template
 * expansion behind config.improv.redirect_url in src/esp_wifi_config_improv.c.
 *
 *   ./test/redirect_url/run.sh
 */
#include <stdio.h>
#include <string.h>
#include "esp_wifi_config_redirect_url.h"

static int failures = 0;

/* want == NULL means "expect 0 / send none". */
static void expect(const char *tmpl, const char *ip, size_t cap, const char *want)
{
    char out[300];
    memset(out, 'X', sizeof(out));
    size_t got = wcfg_redirect_url_build(tmpl, ip, out, cap);
    int ok;
    if (!want) {
        ok = (got == 0);
    } else {
        ok = (got == strlen(want)) && strcmp(out, want) == 0;
    }
    /* Never write past cap, whatever the outcome. */
    if (cap < sizeof(out) && out[cap] != 'X') ok = 0;
    if (!ok) {
        failures++;
        printf("FAIL: tmpl=%s%s%s ip=%s cap=%zu -> %zu \"%.*s\" (want %s)\n",
               tmpl ? "\"" : "", tmpl ? tmpl : "NULL", tmpl ? "\"" : "",
               ip ? ip : "NULL", cap, got, (int)got, out, want ? want : "0");
    }
}

int main(void)
{
    const char *ip = "192.168.1.100";

    expect(NULL,                   ip, 64, NULL);                              /* NULL */
    expect("",                     ip, 64, NULL);                              /* "" */
    expect("http://mydevice.local/", ip, 64, "http://mydevice.local/");       /* no {ip} */
    expect("{ip}/setup",           ip, 64, "192.168.1.100/setup");            /* start */
    expect("http://{ip}:8080/x",   ip, 64, "http://192.168.1.100:8080/x");    /* middle */
    expect("http://{ip}",          ip, 64, "http://192.168.1.100");           /* end */
    expect("{ip}",                 ip, 64, "192.168.1.100");                  /* whole */
    expect("http://{ip}/{ip}",     ip, 64, "http://192.168.1.100/{ip}");      /* first only */
    expect("%s%n{ip}%x",           ip, 64, "%s%n192.168.1.100%x");            /* not a format */
    expect("http://{ip",           ip, 64, "http://{ip");                     /* partial token */
    expect("http://{ip}",          NULL, 64, "http://");                      /* NULL ip */

    /* Fit boundary: "http://192.168.1.100" is 20 chars, needs cap 21. */
    expect("http://{ip}",          ip, 21, "http://192.168.1.100");
    expect("http://{ip}",          ip, 20, NULL);                              /* one short */
    expect("http://mydevice.local/", ip, 22, NULL);                           /* literal one short */
    expect("http://{ip}",          ip, 0,  NULL);

    /* Too long for the largest Improv payload (255 bytes incl. length byte). */
    char big[300];
    memset(big, 'a', 260); big[260] = '\0';
    memcpy(big, "{ip}", 4);
    expect(big,                    ip, 255, NULL);

    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("redirect_url: all passed\n");
    return 0;
}
