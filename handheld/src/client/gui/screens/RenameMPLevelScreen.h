#ifndef NET_MINECRAFT_CLIENT_GUI_SCREENS__RenameMPLevelScreen_H__
#define NET_MINECRAFT_CLIENT_GUI_SCREENS__RenameMPLevelScreen_H__

#include "../Screen.h"

#include "../components/ImageButton.h"
#include "../components/Button.h"
#include "../components/TextBox.h"

class RenameMPLevelScreen: public Screen
{
public:
    RenameMPLevelScreen(const std::string& levelId);
    virtual ~RenameMPLevelScreen();

    void setupPositions() override;
    void init() override;
    void tick() override;
    void render(int xm, int ym, float a) override;
    // 3DS: prompt on top, textbox/buttons on the bottom (without a
    // top path the top screen stays white on hardware).
#ifdef __3DS__
    bool renderOnTopScreen3ds() override { return true; }
#endif
    void buttonClicked(Button* button) override;
private:
    Touch::THeader bHeader;
    Touch::TButton bSave;
    Touch::TButton bCancel;
    TextBox bLevelName;

#if 0
    virtual void init();
	virtual void render(int xm, int ym, float a);
#endif

private:
    std::string _levelId;
};

#endif /*NET_MINECRAFT_CLIENT_GUI_SCREENS__RenameMPLevelScreen_H__*/
