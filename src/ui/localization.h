// Copyright (c) 2015 Sergio Gonzalez. All rights reserved.
// License: https://github.com/serge-rgb/milton#license

#pragma once


void init_localization();


struct MiltonBindings;
enum Texts
{
#define ENTRY(id, en, es) id,
#include "messages.inl"
#undef ENTRY
    TXT_Count,
    TXT_Action_FIRST = TXT_Action_DECREASE_BRUSH_SIZE,
};

char* loc(Texts id);
const char* loc_window(Texts id);
enum class Language { English, Spanish };
Language current_language();
void set_language(Language language, bool save = true);
void load_language();
void localization_bindings(const MiltonBindings* bindings);
