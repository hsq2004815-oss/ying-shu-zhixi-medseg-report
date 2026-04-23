/********************************* Includes ***********************************/
#include    "goahead.h"
#include    "loginmanage.h"
#include    "cJSON.h"

/********************************* Defines ************************************/



/********************************* Forwards ***********************************/



/*
    Output an error message and cleanup
 */
PUBLIC void websResponseJs(Webs *wp, int code, char * resp_target, char * datas, char * resp_msg)
{

    char       *buf;
    assert(wp);
    buf = sfmt("{\"resp_code\": %d, \"resp_target\": %s, \"datas\": %s, \"resp_msg\": \"%s\"}",
    		code, resp_target, datas, resp_msg);

    printf("websResponse: %s\n", buf);
    websResponse(wp, code, buf);
    wfree(buf);
}

/***************************************************************************************************
** 函数名称: func_action_mylogin
** 功能描述: 登录管理
** 输　入    : wp 
** 输　出    : 无
** 全局变量:
** 调用模块:
***************************************************************************************************/
void func_action_mylogin(Webs *wp)
{
    char * name = websGetVar(wp, "username", "");
    char * pass = websGetVar(wp, "password", "");
    int success = 0;
    const char *role = "viewer";

    printf("maintenance login request :<%s>\n", name);

    if ((strcmp(name, "admin") == 0 && strcmp(pass, "123456") == 0) ||
        (strcmp(name, "maint") == 0 && strcmp(pass, "123456") == 0) ||
        (strcmp(name, "root") == 0 && strcmp(pass, "root") == 0)) {
        success = 1;
        if (strcmp(name, "admin") == 0) {
            role = "admin";
        } else {
            role = "maintainer";
        }
    }

    if (success) {
        char datas[128] = {0};
        snprintf(datas, sizeof(datas),
            "{\"username\":\"%s\",\"role\":\"%s\",\"project\":\"edge-maintain\"}",
            name, role);
    	websResponseJs(wp, 0, "null", datas, "login success");
    } else {
    	websResponseJs(wp, -1, "null", "null", "login error");
    }
    websDone(wp);
}
