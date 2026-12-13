import 'gateway_status.dart';
import 'weather_data.dart';

/// A single Firebase snapshot drives all risk views. A change of decision,
/// source or sensor health also invalidates outstanding AI replies, even if
/// another sample restores the original decision before the response arrives.
class LiveStation {
  WeatherData? _latest;
  WeatherData reading = WeatherData.empty();
  GatewayStatus? get gateway => _latest?.gateway;
  int revision = 0;
  int serverOffsetMs = 0;
  Record? _context;

  void accept(WeatherData d, DateTime now) {
    _latest = d;
    reading = d;
    refresh(now);
  }

  bool refresh(DateTime now) {
    final sample = _latest;
    if (sample == null) return false;
    final serverNow = now.add(Duration(milliseconds: serverOffsetMs));
    final fresh = sample.isFresh(serverNow);
    if (fresh) {
      reading = sample;
    } else if (reading.isOnline) {
      reading = sample.offline;
    }
    final context = (
      fresh,
      reading.alert,
      reading.sensorFlags,
      gateway?.nodeId,
      gateway?.source,
      gateway?.feed(serverNow),
    );
    if (_context == context) return false;
    _context = context;
    revision++;
    return true;
  }

  bool canUseAdvice(int requestRevision, DateTime now) =>
      revision == requestRevision &&
      reading.alert != null &&
      reading.isFresh(now.add(Duration(milliseconds: serverOffsetMs)));
}
