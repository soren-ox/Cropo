// Local event-loop probe. Draw only synthetic content. No hotkey or clipboard access.
#include "appearance.h"
#include "capturestudy.h"
#include <QApplication>
#include <QPainter>
#include <QElapsedTimer>
#include <QTimer>
#include <algorithm>
#include <cstdio>
class Fixture : public QWidget {
public:
    int tick=0;
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(),QColor("#eeeef2"));
        for(int i=-1;i<=10;++i) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor::fromHsv((i+1)*29,240,250));
            p.drawRoundedRect(QRectF(i*100 + tick%100,140,92,240),26,26);
        }
    }
};
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    app.setQuitOnLastWindowClosed(false);
    app.setStyle("Fusion");
    app.setStyleSheet(Appearance::styleSheet());
    Appearance::setOptions({true,false,false});
    Fixture ground;
    ground.setWindowFlags(Qt::Tool|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint);
    ground.setAttribute(Qt::WA_ShowWithoutActivating);
    ground.setGeometry(50,50,800,600);
    ground.show();
    RoundedDialog surface;
    surface.setObjectName("alpinePanel");
    surface.setWindowFlags(surface.windowFlags()|Qt::WindowStaysOnTopHint);
    surface.setAttribute(Qt::WA_ShowWithoutActivating);
    surface.setGeometry(130,130,620,430);
    CaptureStudy artwork(&surface);
    QTimer pulse;
    pulse.setTimerType(Qt::PreciseTimer);
    QElapsedTimer clock;
    double show=0,first=0,last=0;
    int changes=0;
    QVariant seen;
    QList<double> times;
    QObject::connect(&pulse,&QTimer::timeout,&app,[&]{
        const double now=clock.nsecsElapsed()/1e6;
        const auto hash=surface.property("glassFingerprint");
        if (hash.isValid() && hash!=seen) {
            if(!first) first=now;
            if(now>=500) ++changes;
            seen=hash;
        }
        if(now>=500)times<<now-last;
        last=now;
        ground.tick+=4;
        ground.update();
        if(now>3500) {
            pulse.stop();
            std::sort(times.begin(),times.end());
            std::printf("DPR=%.2f show_ms=%.2f first_sample_ms=%.2f updates_3s=%d timer_16ms_n=%lld p50_ms=%.2f p95_ms=%.2f max_ms=%.2f\n",surface.devicePixelRatioF(),show,first,changes,(long long)times.size(),times[times.size()/2],times[int(times.size()*.95)],times.back());
            std::fflush(stdout);
            surface.hide();
            ground.hide();
            std::fprintf(stderr,"windows hidden\n");
            app.exit(changes>0?0:1);
        }
    });
    QTimer::singleShot(300,&app,[&]{clock.start();surface.show();show=clock.nsecsElapsed()/1e6;pulse.start(16);});
    int code=app.exec();
    std::fprintf(stderr,"event loop stopped\n");return code;
}
