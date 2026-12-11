#ifndef APPPLATFORM_3DS_H__
#define APPPLATFORM_3DS_H__

#include <string>
#include <png.h>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(__3DS__)
#include <3ds.h>
#endif

#include "AppPlatform.h"
#include "NinecraftApp.h"
#include "platform/log.h"

// Разрешение верхнего экрана 3DS
static const int width = 400;
static const int height = 240;

static std::string _3ds_keyboard_text = "";

class AppPlatform_3ds : public AppPlatform
{
public:
	bool supportsTouchscreen() override { return true; }

	int getScreenWidth() override { return width; }
	int getScreenHeight() override { return height; }

	void buyGame() override {
		LOGI("buyGame() called, stubbed for 3DS.\n");
	}

	void showKeyboard() override {
#if defined(__3DS__)
		SwkbdState swkbd;
		char mybuf[512] = {0};

		// Инициализируем стандартную клавиатуру 3DS с 2 кнопками (ОК/Отмена)
		swkbdInit(&swkbd, SWKBD_TYPE_NORMAL, 2, -1);
		swkbdSetValidation(&swkbd, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
		swkbdSetFeatures(&swkbd, SWKBD_DARKEN_TOP_SCREEN);
		swkbdSetHintText(&swkbd, "Enter text");

		// Показываем клавиатуру и ждем ввода
		SwkbdButton button = swkbdInputText(&swkbd, mybuf, sizeof(mybuf));

		if (button == SWKBD_BUTTON_CONFIRM) {
			_3ds_keyboard_text = std::string(mybuf);
		} else {
			_3ds_keyboard_text = "";
		}
#endif
	}

	void hideKeyboard() override {
	}

	bool isKeyboardVisible() override {
		return false;
	}

	std::string getKeyboardInput() override {
		return _3ds_keyboard_text;
	}

	bool isPowerVR() override {
		return false;
	}

	std::string defaultUsername() override {
#if defined(__3DS__)
		u16 username_utf16[16] = {0};
		char username_utf8[64] = {0};

		// Читаем имя профиля из настроек 3DS
		if (R_SUCCEEDED(cfguInit())) {
			// 0x000A0000 - Блок памяти, где хранится никнейм консоли
			if (R_SUCCEEDED(CFGU_GetConfigInfoBlk2(sizeof(username_utf16), 0x000A0000, (u8*)username_utf16))) {
				// Конвертируем UTF-16 в UTF-8
				utf16_to_utf8((uint8_t*)username_utf8, username_utf16, sizeof(username_utf8) - 1);
				cfguExit();
				return std::string(username_utf8);
			}
			cfguExit();
		}
#endif
		return "Player";
	}

	BinaryBlob readAssetFile(const std::string& filename) override {
		std::string fullAssetPath = "sdmc:/3ds/minecraftpe/" + filename;

		FILE* fd = fopen(fullAssetPath.c_str(), "rb");
		if (!fd) {
			fullAssetPath = "romfs:/" + filename;
			fd = fopen(fullAssetPath.c_str(), "rb");
			if (!fd) {
				fullAssetPath = "romfs:/data/" + filename;
				fd = fopen(fullAssetPath.c_str(), "rb");
				if (!fd) {
					LOGI("failed to open: %s\n", fullAssetPath.c_str());
					return BinaryBlob();
				}
			}
		}

		fseek(fd, 0, SEEK_END);
		size_t size = ftell(fd);
		fseek(fd, 0, SEEK_SET);

		BinaryBlob blob;
		blob.size = size;
		blob.data = new unsigned char[blob.size];

		size_t rd = fread(blob.data, 1, blob.size, fd);
		fclose(fd);

		if (rd != (size_t)blob.size) {
			LOGI("wrong size read: %s\n", fullAssetPath.c_str());
			delete[] blob.data;
			return BinaryBlob();
		}

		return blob;
	}

	TextureData loadTexture(const std::string& filename_, bool textureFolder) override {
		TextureData out;
		out.data = nullptr;

		std::string filepath = textureFolder ? "romfs:/images/" + filename_ : "romfs:/" + filename_;
		
		FILE* fd = fopen(filepath.c_str(), "rb");
		if (!fd) {
			filepath = textureFolder ? "romfs:/data/images/" + filename_ : "romfs:/data/" + filename_;
			fd = fopen(filepath.c_str(), "rb");
			if (!fd) {
				filepath = "sdmc:/3ds/minecraftpe/images/" + filename_;
				fd = fopen(filepath.c_str(), "rb");
				if (!fd) {
					LOGI("failed to open: %s\n", filepath.c_str());
					return out;
				}
			}
		}

		png_structp pngPtr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
		if (!pngPtr) {
			fclose(fd);
			return out;
		}

		png_infop infoPtr = png_create_info_struct(pngPtr);
		if (!infoPtr) {
			png_destroy_read_struct(&pngPtr, NULL, NULL);
			fclose(fd);
			return out;
		}

		png_bytep* volatile rowPtrs = nullptr;
		unsigned char* volatile pixelData = nullptr;
		if (setjmp(png_jmpbuf(pngPtr))) {
			delete[] rowPtrs;
			delete[] pixelData;
			out.data = nullptr;
			png_destroy_read_struct(&pngPtr, &infoPtr, (png_infopp)0);
			fclose(fd);
			return out;
		}

		png_init_io(pngPtr, fd);
		png_read_info(pngPtr, infoPtr);

		out.w = png_get_image_width(pngPtr, infoPtr);
		out.h = png_get_image_height(pngPtr, infoPtr);

		png_byte colorType = png_get_color_type(pngPtr, infoPtr);
		png_byte bitDepth = png_get_bit_depth(pngPtr, infoPtr);
		if (bitDepth == 16)
			png_set_strip_16(pngPtr);
		if (colorType == PNG_COLOR_TYPE_PALETTE)
			png_set_palette_to_rgb(pngPtr);
		if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8)
			png_set_expand_gray_1_2_4_to_8(pngPtr);
		if (png_get_valid(pngPtr, infoPtr, PNG_INFO_tRNS))
			png_set_tRNS_to_alpha(pngPtr);
		if (colorType == PNG_COLOR_TYPE_RGB ||
			colorType == PNG_COLOR_TYPE_GRAY ||
			colorType == PNG_COLOR_TYPE_PALETTE)
			png_set_filler(pngPtr, 0xFF, PNG_FILLER_AFTER);
		if (colorType == PNG_COLOR_TYPE_GRAY ||
			colorType == PNG_COLOR_TYPE_GRAY_ALPHA)
			png_set_gray_to_rgb(pngPtr);

		png_read_update_info(pngPtr, infoPtr);

		png_bytep* rows = new png_bytep[out.h];
		unsigned char* pixels = new unsigned char[4 * out.w * out.h];
		rowPtrs = rows;
		pixelData = pixels;
		out.data = pixels;
		out.memoryHandledExternally = false;

		int rowStrideBytes = 4 * out.w;
		for (int i = 0; i < out.h; i++) {
			rows[i] = (png_bytep)&pixels[i * rowStrideBytes];
		}

		png_read_image(pngPtr, rows);

		png_destroy_read_struct(&pngPtr, &infoPtr, (png_infopp)0);
		delete[] rows;
		fclose(fd);

		return out;
	}
};

#endif