#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "cJSON.h"
#include "image_message.h"
}

namespace {

std::string encode(const std::string &in)
{
    std::vector<char> out(image_base64_len(in.size()) + 1, 'x');
    size_t n = image_base64_encode(reinterpret_cast<const unsigned char *>(in.data()), in.size(), out.data());
    return std::string(out.data(), n);
}

// Minimal base64 decoder, to check the encoder round-trips (not part of the firmware).
std::vector<unsigned char> decode(const std::string &b64)
{
    std::vector<unsigned char> out;
    unsigned acc = 0;
    int bits = 0;
    for (char c : b64) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else break;   // '=' padding
        acc = (acc << 6) | static_cast<unsigned>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<unsigned char>((acc >> bits) & 0xFF));
        }
    }
    return out;
}

std::string build(const char *id, const std::vector<unsigned char> &jpeg)
{
    size_t len = image_message_len(id, jpeg.size());
    std::vector<char> out(len + 1, 'x');
    size_t n = image_message_build(out.data(), out.size(), id, jpeg.data(), jpeg.size());
    EXPECT_EQ(n, len);
    return std::string(out.data(), n);
}

const std::vector<unsigned char> kJpeg = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0xFF, 0xD9};

}  // namespace

// RFC 4648 section 10 test vectors.
TEST(Base64, Rfc4648Vectors)
{
    EXPECT_EQ(encode(""), "");
    EXPECT_EQ(encode("f"), "Zg==");
    EXPECT_EQ(encode("fo"), "Zm8=");
    EXPECT_EQ(encode("foo"), "Zm9v");
    EXPECT_EQ(encode("foob"), "Zm9vYg==");
    EXPECT_EQ(encode("fooba"), "Zm9vYmE=");
    EXPECT_EQ(encode("foobar"), "Zm9vYmFy");
}

TEST(Base64, LengthMatchesTheOutput)
{
    for (size_t n = 0; n < 20; n++) {
        std::string in(n, 'a');
        EXPECT_EQ(image_base64_len(n), encode(in).size()) << "n=" << n;
    }
}

TEST(Base64, AllByteValuesRoundTrip)
{
    std::string in;
    for (int i = 0; i < 256; i++) in.push_back(static_cast<char>(i));
    auto back = decode(encode(in));
    ASSERT_EQ(back.size(), in.size());
    EXPECT_EQ(0, memcmp(back.data(), in.data(), in.size()));
}

TEST(ItemId, UsesThePictureNumber)
{
    char id[16];
    image_item_id(id, sizeof(id), 7);
    EXPECT_STREQ(id, "cam_7");
}

TEST(ItemId, IsTruncatedNotOverflowed)
{
    char id[4];
    image_item_id(id, sizeof(id), 12345);
    EXPECT_EQ(strlen(id), 3u);
}

TEST(ImageMessage, IsAConversationItemCreateWithAnInputImage)
{
    cJSON *root = cJSON_Parse(build("cam_3", kJpeg).c_str());
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(cJSON_GetObjectItem(root, "type")->valuestring, "conversation.item.create");
    cJSON *item = cJSON_GetObjectItem(root, "item");
    ASSERT_NE(item, nullptr);
    EXPECT_STREQ(cJSON_GetObjectItem(item, "id")->valuestring, "cam_3");
    EXPECT_STREQ(cJSON_GetObjectItem(item, "type")->valuestring, "message");
    EXPECT_STREQ(cJSON_GetObjectItem(item, "role")->valuestring, "user");
    cJSON *content = cJSON_GetObjectItem(item, "content");
    ASSERT_EQ(cJSON_GetArraySize(content), 1);
    cJSON *part = cJSON_GetArrayItem(content, 0);
    EXPECT_STREQ(cJSON_GetObjectItem(part, "type")->valuestring, "input_image");
    cJSON_Delete(root);
}

TEST(ImageMessage, TheDataUrlCarriesTheJpegBytes)
{
    cJSON *root = cJSON_Parse(build("cam_1", kJpeg).c_str());
    ASSERT_NE(root, nullptr);
    cJSON *part = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "item"), "content"), 0);
    std::string url = cJSON_GetObjectItem(part, "image_url")->valuestring;
    const std::string prefix = "data:image/jpeg;base64,";
    ASSERT_EQ(url.compare(0, prefix.size(), prefix), 0);
    EXPECT_EQ(decode(url.substr(prefix.size())), kJpeg);
    cJSON_Delete(root);
}

TEST(ImageMessage, TheIdIsOptional)
{
    cJSON *root = cJSON_Parse(build(nullptr, kJpeg).c_str());
    ASSERT_NE(root, nullptr);
    cJSON *item = cJSON_GetObjectItem(root, "item");
    EXPECT_EQ(cJSON_GetObjectItem(item, "id"), nullptr);
    EXPECT_STREQ(cJSON_GetObjectItem(item, "role")->valuestring, "user");
    cJSON_Delete(root);
}

TEST(ImageMessage, LengthMatchesWithAndWithoutId)
{
    for (const char *id : {static_cast<const char *>(nullptr), "cam_9"}) {
        std::string msg = build(id, kJpeg);
        EXPECT_EQ(msg.size(), image_message_len(id, kJpeg.size()));
        EXPECT_EQ(strlen(msg.c_str()), msg.size());
    }
}

TEST(ImageMessage, ALargePictureWorks)
{
    std::vector<unsigned char> big(70000);
    for (size_t i = 0; i < big.size(); i++) big[i] = static_cast<unsigned char>(i * 31 + 7);
    cJSON *root = cJSON_Parse(build("cam_2", big).c_str());
    ASSERT_NE(root, nullptr);
    cJSON *part = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(root, "item"), "content"), 0);
    std::string url = cJSON_GetObjectItem(part, "image_url")->valuestring;
    EXPECT_EQ(decode(url.substr(strlen("data:image/jpeg;base64,"))), big);
    cJSON_Delete(root);
}

TEST(ImageMessage, RejectsABufferThatIsTooSmall)
{
    size_t len = image_message_len("cam_1", kJpeg.size());
    std::vector<char> out(len, 'x');   // one byte short: no room for the NUL
    EXPECT_EQ(image_message_build(out.data(), out.size(), "cam_1", kJpeg.data(), kJpeg.size()), 0u);
}

TEST(ImageMessage, RejectsAnEmptyPicture)
{
    char out[256];
    EXPECT_EQ(image_message_len("cam_1", 0), 0u);
    EXPECT_EQ(image_message_build(out, sizeof(out), "cam_1", kJpeg.data(), 0), 0u);
}

TEST(ImageMessage, RejectsIdsThatWouldNeedEscaping)
{
    EXPECT_EQ(image_message_len("cam\"1", 10), 0u);
    EXPECT_EQ(image_message_len("cam 1", 10), 0u);
    EXPECT_EQ(image_message_len("", 10), 0u);
    EXPECT_EQ(image_message_len("a_very_long_item_id_that_is_over_32_characters", 10), 0u);
    EXPECT_GT(image_message_len("cam_1", 10), 0u);
}

TEST(DeleteMessage, NamesTheItem)
{
    char out[128];
    size_t n = image_delete_message_build(out, sizeof(out), "cam_4");
    ASSERT_GT(n, 0u);
    cJSON *root = cJSON_Parse(out);
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(cJSON_GetObjectItem(root, "type")->valuestring, "conversation.item.delete");
    EXPECT_STREQ(cJSON_GetObjectItem(root, "item_id")->valuestring, "cam_4");
    cJSON_Delete(root);
}

TEST(DeleteMessage, RejectsABadIdOrASmallBuffer)
{
    char out[128];
    EXPECT_EQ(image_delete_message_build(out, sizeof(out), "bad\"id"), 0u);
    EXPECT_EQ(image_delete_message_build(out, sizeof(out), nullptr), 0u);
    char tiny[8];
    EXPECT_EQ(image_delete_message_build(tiny, sizeof(tiny), "cam_4"), 0u);
}

TEST(DeleteMessage, LengthMatchesTheBuiltMessage)
{
    char out[128];
    size_t n = image_delete_message_build(out, sizeof(out), "cam_12");
    EXPECT_EQ(n, image_delete_message_len("cam_12"));
    EXPECT_EQ(n, strlen(out));
    EXPECT_EQ(image_delete_message_len("bad id"), 0u);
    EXPECT_EQ(image_delete_message_len(nullptr), 0u);
}

// ---- response.create

namespace {
std::string response_message(const char *instructions)
{
    char out[1024];
    size_t n = image_response_message_build(out, sizeof(out), instructions);
    EXPECT_GT(n, 0u);
    EXPECT_EQ(n, strlen(out));
    return std::string(out, n);
}
}  // namespace

TEST(ResponseMessage, IsAPlainResponseCreateWithoutInstructions)
{
    cJSON *root = cJSON_Parse(response_message(nullptr).c_str());
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(cJSON_GetObjectItem(root, "type")->valuestring, "response.create");
    EXPECT_EQ(cJSON_GetObjectItem(root, "response"), nullptr);
    cJSON_Delete(root);
}

TEST(ResponseMessage, CarriesTheInstructionsForOneResponse)
{
    cJSON *root = cJSON_Parse(response_message("The camera failed. Say so.").c_str());
    ASSERT_NE(root, nullptr);
    EXPECT_STREQ(cJSON_GetObjectItem(root, "type")->valuestring, "response.create");
    cJSON *response = cJSON_GetObjectItem(root, "response");
    ASSERT_NE(response, nullptr);
    EXPECT_STREQ(cJSON_GetObjectItem(response, "instructions")->valuestring, "The camera failed. Say so.");
    cJSON_Delete(root);
}

TEST(ResponseMessage, EscapesQuotesBackslashesAndControlCharacters)
{
    const char *text = "say \"hi\" \\ now\nnew line\ttab\x01";
    cJSON *root = cJSON_Parse(response_message(text).c_str());
    ASSERT_NE(root, nullptr) << "the message is not valid JSON";
    cJSON *response = cJSON_GetObjectItem(root, "response");
    EXPECT_STREQ(cJSON_GetObjectItem(response, "instructions")->valuestring, text);
    cJSON_Delete(root);
}

TEST(ResponseMessage, RejectsABufferThatIsTooSmall)
{
    char tiny[16];
    EXPECT_EQ(image_response_message_build(tiny, sizeof(tiny), nullptr), 0u);
    EXPECT_EQ(image_response_message_build(tiny, sizeof(tiny), "x"), 0u);
    char small[80];
    EXPECT_EQ(image_response_message_build(small, sizeof(small), "a fairly long instruction text that does not fit"), 0u);
    EXPECT_EQ(image_response_message_build(nullptr, 100, nullptr), 0u);
}

TEST(ResponseMessage, ExactlyFittingBufferWorks)
{
    char probe[1024];
    size_t n = image_response_message_build(probe, sizeof(probe), "abc");
    ASSERT_GT(n, 0u);
    std::vector<char> exact(n + 1);
    EXPECT_EQ(image_response_message_build(exact.data(), exact.size(), "abc"), n);
    std::vector<char> one_short(n);
    EXPECT_EQ(image_response_message_build(one_short.data(), one_short.size(), "abc"), 0u);
}
