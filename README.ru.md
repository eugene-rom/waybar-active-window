# waybar-active-window

[English](README.md) | **Русский**

Нативный CFFI-виджет для Waybar (`cffi/active-window`) на C++20 + GTK3 для `labwc` и других wlroots-композиторов с поддержкой протокола `wlr-foreign-toplevel-management-unstable-v1`.

![Скриншот waybar-active-window](screenshot.png)

## Возможности
- Кнопки управления активным окном: **Закрыть (`×`)**, **Свернуть (`–`)**, **Развернуть/Восстановить (`□`/`❐`)**.
- Опциональная иконка активного приложения из текущей системной темы иконок GTK (или заданной через `icon-theme`) с поиском по `.desktop`, `StartupWMClass` и `app_id`.
- Заголовок активного окна с обрезкой `…` и полным текстом во всплывающей подсказке.
- Действия мышью по заголовку:
  - **ЛКМ** — активировать окно (если в режиме привязки к монитору оно сейчас не в фокусе)
  - **Двойной ЛКМ** — Развернуть / Восстановить
  - **СКМ** — Закрыть окно
  - **ПКМ** — Контекстное GTK-меню (Свернуть / Развернуть-Восстановить / Полный экран / Закрыть)
- Привязка к монитору (`"output": "eDP-1"`): показывает активное или последнее использованное окно конкретного монитора (с CSS-классом `.inactive`, когда фокус на другом мониторе) и поддерживает hotplug мониторов.
- Автоматически скрывается, когда нет открытых/активных окон.
- Работает прямо внутри цикла событий GTK/GLib самого Waybar без опроса и лишних фоновых процессов.

## Сборка и установка
Зависимости: `g++`, `gcc`, `make`, `pkg-config`, `libgtk-3-dev`, `libwayland-dev` (`wayland-client` + `wayland-scanner`) и Waybar, собранный с поддержкой CFFI.

```bash
make
make install   # ставит в ~/.config/waybar/cffi/libwaybar_active_window.so
```

## Настройка

Подключение в `~/.config/waybar/config.jsonc`:
```jsonc
"modules-left": [
  "cffi/active-window"
],

"cffi/active-window": {
  "module_path": "/home/user/.config/waybar/cffi/libwaybar_active_window.so",
  "output": "eDP-1",       // необязательно: привязка к конкретному монитору (если не задано — глобально)
  "buttons": "always",     // "always" | "maximized" | "never"
  "show-icon": false,
  "icon-size": 22,
  "max-length": 48
  // "icon-theme": "Humanity-Dark"  // необязательно; по умолчанию берёт текущую тему GTK
}
```

### Стилизация (`~/.config/waybar/style.css`)
Доступные ID и CSS-классы:
- `#active-window` (`.inactive`, когда в режиме привязки к монитору фокус на другом экране)
- `#active-window-buttons`, `#active-window button.win-btn` (`.close`, `.min`, `.max`, `.maximized`)
- `#active-window-title-box`, `#active-window-icon`, `#active-window-title`
- `#active-window-menu`

Пример стилей:
```css
#active-window {
  margin: 4px 2px;
  padding: 0 8px 0 4px;
  border-radius: 6px;
  background-color: #242724;
  color: #cdd6cd;
}

#active-window.inactive {
  background-color: #1c1e1c;
}

#active-window.inactive #active-window-title,
#active-window.inactive button.win-btn {
  color: #7f847f;
}

#active-window button.win-btn {
  padding: 0 4px;
  margin: 0 1px;
  min-width: 22px;
  min-height: 22px;
  border-radius: 4px;
  background: transparent;
  background-image: none;
  box-shadow: none;
  text-shadow: none;
  color: #cdd6cd;
  font-weight: bold;
}

#active-window button.win-btn:hover {
  background: #454745;
  background-image: none;
  box-shadow: none;
  color: #ffffff;
}

#active-window button.win-btn.close:hover {
  background: #c01c28;
  background-image: none;
  box-shadow: none;
  color: #ffffff;
}
```

## Использование ИИ
Этот проект написан с помощью ИИ, протестирован и используется на реальном оборудовании.
