#pragma once

#include <Foundation/Basics.h>

/// Prints one line and counts the failures.
void Check(bool bOk, const char* szWhat, double fValue = 0.0);
void Info(const char* szWhat, double a, double b = 0.0, double c = 0.0);

/// The plugin in a world with physics, on a renderer without a graphics card.
void TestScene();
