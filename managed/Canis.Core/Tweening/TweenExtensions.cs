using System.Numerics;
namespace Canis.Tweening;

public static class TweenExtensions
{
    public static Tween TweenMove(this Transform _target, Vector3 _end, double _seconds) => Tween.Property(_target, 0, _end, _seconds);
    public static Tween TweenLocalMove(this Transform _target, Vector3 _end, double _seconds) => Tween.Property(_target, 1, _end, _seconds);
    public static Tween TweenScale(this Transform _target, Vector3 _end, double _seconds) => Tween.Property(_target, 2, _end, _seconds);
    public static Tween TweenRotateQuaternion(this Transform _target, Quaternion _end, double _seconds) => Tween.Property(_target, 3, _end, _seconds);
    public static Tween TweenLocalRotateQuaternion(this Transform _target, Quaternion _end, double _seconds) => Tween.Property(_target, 4, _end, _seconds);
    public static Tween TweenColor(this Model _target, Vector4 _end, double _seconds) => Tween.Property(_target, 5, _end, _seconds);
    public static Tween TweenFade(this Model _target, float _end, double _seconds) => Tween.Property(_target, 6, _end, _seconds);
    public static Tween TweenColor(this Text _target, Vector4 _end, double _seconds) => Tween.Property(_target, 7, _end, _seconds);
    public static Tween TweenFade(this Text _target, float _end, double _seconds) => Tween.Property(_target, 8, _end, _seconds);
    public static Tween TweenColor(this Sprite2D _target, Vector4 _end, double _seconds) => Tween.Property(_target, 9, _end, _seconds);
    public static Tween TweenFade(this Sprite2D _target, float _end, double _seconds) => Tween.Property(_target, 10, _end, _seconds);
    public static Tween TweenAnchorPos(this RectLayout _target, Vector2 _end, double _seconds) => Tween.Property(_target, 11, _end, _seconds);
    public static Tween TweenFade(this AudioSource _target, float _end, double _seconds) => Tween.Property(_target, 12, _end, _seconds);
    public static Tween TweenFieldOfView(this Camera _target, float _end, double _seconds) => Tween.Property(_target, 13, _end, _seconds);
    public static Tween TweenIntensity(this PointLight _target, float _end, double _seconds) => Tween.Property(_target, 14, _end, _seconds);
    public static Tween TweenIntensity(this DirectionalLight _target, float _end, double _seconds) => Tween.Property(_target, 15, _end, _seconds);
    public static Tween TweenColor(this Material _target, Vector4 _end, double _seconds) => Tween.Property(_target, 16, _end, _seconds);
    public static Tween TweenFade(this Material _target, float _end, double _seconds) => Tween.Property(_target, 17, _end, _seconds);
    public static void TweenKill(this NativeComponent _target) { _target.Validate(); Tween.Kill(_target.entity); }
}
