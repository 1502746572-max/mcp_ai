#include "http/http.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "xiaozhi_cam.h"

#define TAG "HTTP_SERVER"

// 处理 GET / 请求（浏览器访问根目录）
static esp_err_t root_handler(httpd_req_t *req)
{
    const char *resp_str = "<html><body><h1>ESP32-S3 Camera Server is Running!</h1>"
                           "<p>Go to <a href='/capture'>/capture</a> to take a photo.</p>"
                           "</body></html>";
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, resp_str, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

// 处理 GET /capture 请求（拍照或返回测试文本）
static esp_err_t capture_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "收到 HTTP 拍照请求！");

    // 检查摄像头是否就绪
    if (!xiaozhi_cam_is_ready())
    {
        ESP_LOGW(TAG, "摄像头未就绪，返回烧录在 Flash 里的假图片！");
        // 计算图片大小
        size_t image_size = image_png_end - image_png_start;

        // 告诉浏览器/Python 这是 PNG 图片
        httpd_resp_set_type(req, "image/png");
        httpd_resp_send(req, (const char *)image_png_start, image_size);
        return ESP_OK;
    }

    // 抓取一帧图片
    camera_fb_t *fb = xiaozhi_cam_get_fb();
    if (fb != NULL)
    {
        ESP_LOGI(TAG, "拍照成功，大小: %d 字节，正在发送...", fb->len);
        httpd_resp_set_type(req, "image/jpeg");
        httpd_resp_send(req, (const char *)fb->buf, fb->len);
        xiaozhi_cam_release_fb(fb);
    }
    else
    {
        ESP_LOGE(TAG, "摄像头抓图失败！");
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    return ESP_OK;
}

// 启动 Web 服务器
void start_camera_web_server(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;      // 监听 80 端口
    config.stack_size = 4096 * 2; // 给足栈空间

    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK)
    {
        httpd_uri_t root_uri = {
            .uri = "/",
            .method = HTTP_GET,
            .handler = root_handler,
            .user_ctx = NULL};
        httpd_register_uri_handler(server, &root_uri);

        httpd_uri_t capture_uri = {
            .uri = "/capture",
            .method = HTTP_GET,
            .handler = capture_handler,
            .user_ctx = NULL};
        httpd_register_uri_handler(server, &capture_uri);

        ESP_LOGI(TAG, "HTTP 摄像头服务器已启动，监听端口 80");
    }
    else
    {
        ESP_LOGE(TAG, "启动 HTTP 服务器失败！");
    }
}