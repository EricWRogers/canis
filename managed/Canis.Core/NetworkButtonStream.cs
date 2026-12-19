namespace Canis;

/// <summary>Sequenced button snapshots over integer requests. One stream per match.
/// Lost releases expire on the host even if a peer stops sending input.</summary>
public sealed class NetworkButtonStream
{
    private readonly string m_key;
    private readonly int m_bits;
    private readonly int m_mask;
    private readonly int m_sequenceMask;
    private readonly Dictionary<uint, (int sequence, int buttons, double time)> m_latest = [];
    private int m_sequence;

    public NetworkButtonStream(string _key, int _buttonCount) {
        if (_buttonCount is < 1 or > 16)
            throw new ArgumentOutOfRangeException(nameof(_buttonCount));

        m_key = _key;
        m_bits = _buttonCount;
        m_mask = (1 << m_bits) - 1;
        m_sequenceMask = int.MaxValue >> m_bits;
    }

    public void Send(int _buttons) {
        if ((_buttons & ~m_mask) != 0)
            throw new ArgumentOutOfRangeException(nameof(_buttons));

        m_sequence = (m_sequence + 1) & m_sequenceMask;
        NetworkSession.SendRequest(m_key, (m_sequence << m_bits) | _buttons);
    }

    public bool Accept(NetworkRequest _request, double _now) {
        if (_request.key != m_key || _request.sender == 0 || _request.value < 0)
            return false;

        int sequence = _request.value >> m_bits;
        if (m_latest.TryGetValue(_request.sender, out var last))
        {
            int advance = (sequence - last.sequence) & m_sequenceMask;
            if (advance == 0 || advance > m_sequenceMask / 2)
                return false;
        }
        m_latest[_request.sender] = (sequence, _request.value & m_mask, _now);
        return true;
    }

    public int Read(uint _sender, double _now, double _timeoutSeconds = 0.3) =>
        m_latest.TryGetValue(_sender, out var value) && _now - value.time <= _timeoutSeconds ? value.buttons : 0;

    public void Forget(uint _sender) => m_latest.Remove(_sender);
}
