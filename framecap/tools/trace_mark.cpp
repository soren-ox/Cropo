// Extract a closed, subpixel isocontour of the supplied two-tone Cropo artwork.
// Usage: trace_mark reference.png path/to/resources
#include <QImage>
#include <QFile>
#include <QDir>
#include <QTextStream>
#include <QLineF>
#include <map>
#include <cmath>
#include <algorithm>
#include <vector>
using Loop=std::vector<QPointF>;
static void fit(const Loop& v,int i,int j,Loop &out) {
    double worst=.48;
    int k=-1;
    auto d=v[j]-v[i];
    for(int u=i+1;u<j;++u){
        auto e=v[u]-v[i];
        double f=std::clamp(QPointF::dotProduct(d,e)/std::max(1e-9,QPointF::dotProduct(d,d)),0.,1.);
        double dist=QLineF(e,d*f).length();
        if(dist>worst){worst=dist;k=u;}
    }
    if(k<0) out.push_back(v[i]);
    else {fit(v,i,k,out);fit(v,k,j,out);}
}
int main(int argc,char**argv){
    if(argc!=3)return 1;
    QImage src(QString::fromLocal8Bit(argv[1]));
    if(src.size()!=QSize(1024,1024))return 2;
    struct Node{QPointF p; std::vector<int> edges;};
    std::map<int,Node> data;
    int stride=src.width()*2;
    for(int y=0;y<src.height()-1;++y)for(int x=0;x<src.width()-1;++x){
        int u=2*x+y*stride;
        const int keys[]={u,u+3,u+stride,u+1};
        const QPointF pts[]={{x+.5,y+.5},{x+1.5,y+.5},{x+1.5,y+1.5},{x+.5,y+1.5}};
        const double z[]={double(qGray(src.pixel(x,y))),double(qGray(src.pixel(x+1,y))),double(qGray(src.pixel(x+1,y+1))),double(qGray(src.pixel(x,y+1)))};
        int first=-1;
        for(int i=0;i<4;++i){
            int j=(i+1)%4;
            if((z[i]>145.5)==(z[j]>145.5))continue;
            int key=keys[i];
            data[key].p=pts[i]+(pts[j]-pts[i])*((145.5-z[i])/(z[j]-z[i]));
            if(first<0)first=key;
            else{data[key].edges.push_back(first);data[first].edges.push_back(key);first=-1;}
        }
    }
    std::vector<Loop> loops;
    while(!data.empty()){
        int n=data.begin()->first;
        Loop raw,result;
        while(data.count(n)){
            auto node=data[n];data.erase(n);
            if(node.edges.size()!=2)return 3;
            raw.push_back(node.p);
            n=data.count(node.edges[0]) ? node.edges[0] : node.edges[1];
        }
        if(raw.size()<32)continue;
        raw.push_back(raw.front());
        fit(raw,0,int(raw.size())-1,result);
        loops.push_back(result);
    }
    QDir dir(QString::fromLocal8Bit(argv[2]));
    QFile head(dir.filePath("cropo-mark.h")),svg(dir.filePath("cropo.svg"));
    if(loops.size()!=10||!head.open(QIODevice::WriteOnly)||!svg.open(QIODevice::WriteOnly)){
        fprintf(stderr,"contours: %d\n",int(loops.size()));return 4;
    }
    QTextStream h(&head),s(&svg);
    h<<"// Generated with tools/trace_mark.cpp. Even-odd contour in the 1024-unit artwork.\n#pragma once\n#include <QPainterPath>\ninline const QPainterPath &cropoMark(){\n    static const auto mark=[] {\n        QPainterPath p;\n";
    s<<"<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 1024 1024\">\n<rect width=\"1024\" height=\"1024\" rx=\"222\" fill=\"#202529\"/>\n<path fill=\"#fff\" fill-rule=\"evenodd\" d=\"";
    for(const auto&loop:loops){
        bool start=true;
        fprintf(stdout,"%d vertices\n",int(loop.size()));
        for(auto p:loop){
            auto x=QString::number(p.x(),'f',2),y=QString::number(p.y(),'f',2);
            h<<"        p."<<(start?"moveTo":"lineTo")<<"("<<x<<", "<<y<<");\n";
            s<<(start?"M":"L")<<x<<" "<<y;
            start=false;
        }
        h<<"        p.closeSubpath();\n";s<<"Z\n";
    }
    h<<"        return p;\n    }();\n    return mark;\n}\n";
    s<<"\"/>\n</svg>\n";
}

