using System;
using System.Collections.Generic;
using System.Numerics;

namespace Canis;

/// <summary>Explicit button links for scripted menus using their own input action maps.</summary>
public sealed class ButtonNavigation
{
    public sealed class Button
    {
        public string id { get; }
        public Button? up, down, left, right;
        public bool defaultSelected;
        public Func<bool> enabled = () => true;
        public Action activate = () => { };
        internal Button(string _id) => id = _id;
    }

    private readonly List<Button> m_buttons = new();
    public Button? selected { get; private set; }
    public bool focusVisible { get; private set; }

    public Button Add(string _id, Action _activate, Func<bool>? _enabled = null, bool _defaultSelected = false)
    {
        var button = new Button(_id) { activate = _activate, defaultSelected = _defaultSelected };
        if (_enabled != null) button.enabled = _enabled;
        m_buttons.Add(button);
        return button;
    }

    public void Reset() { selected = null; }
    public void UsePointer() { focusVisible = false; }
    public void Hover(Button? _button)
    {
        focusVisible = false;
        selected = _button != null && _button.enabled() ? _button : null;
    }

    public void Refresh()
    {
        if (selected != null && selected.enabled()) return;
        selected = m_buttons.Find(button => button.defaultSelected && button.enabled());
    }

    public void Move(Vector2 _direction)
    {
        if (_direction == Vector2.Zero) return;
        focusVisible = true;
        bool hadSelection = selected != null && selected.enabled();
        Refresh();
        if (!hadSelection || selected == null) return;
        Button? Next(Button _button) => _direction.Y > 0 ? _button.up : _direction.Y < 0 ? _button.down :
            _direction.X < 0 ? _button.left : _button.right;
        // Disabled entries may remain in a graph (for example a client-only lobby).
        var next = Next(selected);
        for (int visited = 0; next != null && visited < m_buttons.Count; visited++, next = Next(next))
            if (next.enabled()) { selected = next; return; }
    }

    public void Confirm()
    {
        focusVisible = true;
        Refresh();
        selected?.activate();
    }
}
