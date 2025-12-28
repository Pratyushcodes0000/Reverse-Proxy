#include <iostream>
#include <unistd.h>
#include <cstring>
#include <arpa/inet.h>
#include <sys/epoll.h>
#include <fcntl.h>
#include <string>
#include <unordered_map>

using namespace std;
constexpr int PORT = 8080;
constexpr int MAX_EVENTS = 10;
unordered_map<int , string> buffer;

struct Backend{
    string ip;
    int port;
};

unordered_map<string,Backend> routes = {
    {"/api/users", {"127.0.0.1", 9001}},
    {"/api/posts", {"127.0.0.1", 9002}},
    {"/api/auth",  {"127.0.0.1", 9003}},  
};

void set_nonblocking(int fd){
int flags = fcntl(fd , F_GETFL , 0);
fcntl(fd,F_SETFL , flags | O_NONBLOCK);
}

Backend* route_lookup(const string& path){
 Backend* best = nullptr;
 size_t best_len = 0;

 for (auto& [prefix,backend]:routes){
    if (path.rfind(prefix,0) == 0){
        if (prefix.size() > best_len){
            best = &backend;
            best_len = prefix.size();
        }

    }
    
 }
  return best;
}

void req_forwarding(int client_fd,const char* method,const char* path,const string& body){
Backend* backend = route_lookup(path);
if(!backend){
 string res = "HTTP/1.1 404 Not Found\r\nContent-Length:0\r\n\r\n";
 send(client_fd,res.c_str(),res.size(),0);  
 return; 
}

int backend_fd = socket(AF_INET,SOCK_STREAM ,0);

sockaddr_in address{};
address.sin_addr.s_addr = INADDR_ANY;
address.sin_family = AF_INET6;
address.sin_port = htons(backend->port);

inet_pton(AF_INET,backend->ip.c_str(),&address.sin_addr);

if (connect(backend_fd , (sockaddr*)&address , sizeof(address))<0){
  string res = "HTTP/1.1 502 Bad Gateway\r\nContent-Length:0\r\n\r\n";
  send(client_fd,res.c_str(),res.size(),0);
  close(backend_fd);
  return;
}

//rebuilding req
string forward_req = 
        string(method) + " " + path + " HTTP/1.1\r\n"
        "Host: backend\r\n"
        "Content-Length: " + to_string(body.size()) + "\r\n\r\n" +
        body;
    
    send(backend_fd,forward_req.c_str(),forward_req.size(),0);

    //relay response(reads data from backend and forwards to client)
    char buff[4096];
    int n;
    while ((n = read(backend_fd,buff,size(buff)))>0){
        send(client_fd,buff,n,0);

    }

    close(backend_fd);
}

int main(){
  int server_fd = socket(AF_INET , SOCK_STREAM , 0);
  set_nonblocking(server_fd);

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = INADDR_ANY;
  address.sin_port = htons(PORT);

  bind(server_fd , (sockaddr*)&address , sizeof(address));
  listen(server_fd , SOMAXCONN);

  cout << "Cache server running on http://localhost:8080\n";

  //creating epoll instance
  int epoll_fd = epoll_create1(0);
  epoll_event ev{};
  ev.data.fd = server_fd;
  ev.events = EPOLLIN;

  epoll_event events[MAX_EVENTS];
  epoll_ctl(epoll_fd , EPOLL_CTL_ADD , server_fd , &ev);
  while (true){
    int n = epoll_wait(epoll_fd , events , MAX_EVENTS , -1);
    for (int i = 0; i < n; i++){
        int fd = events[i].data.fd;
        
        //new connection(server event)
        if (fd == server_fd){
           int client_fd = accept(server_fd , nullptr,nullptr);
           set_nonblocking(client_fd);

           epoll_event client_ev{};
           client_ev.data.fd = client_fd;
           client_ev.events = EPOLLIN | EPOLLHUP |EPOLLERR;

           epoll_ctl(epoll_fd , EPOLL_CTL_ADD , client_fd , &client_ev);
        }else{
            //client event
           char buffer[5000];
           int bytes = read(fd,buffer,sizeof(buffer)-1);

           if (bytes <= 0){
             close(fd);
             continue;
           }

           string request(buffer,bytes);

           //split headers and body
           size_t sep = request.find("\r\n\r\n");
           if(sep == string::npos) continue;

           string headers = request.substr(0,sep);
           string body = request.substr(sep+4);

           //parse request line
           size_t line_end = headers.find("\r\n");
           string request_line = headers.substr(0,line_end);

           char method[100] , path[100] , version[100];
           sscanf(request_line.c_str(),"%s %s %s" , method,path,version);
           
           //parse content length
           int content_length = 0;
           auto cl_pos = headers.find("Content-Length:");
           if (cl_pos != string::npos){
             cl_pos += strlen("Content-Length:");
             content_length = atoi(headers.c_str()+cl_pos);
           }

           //reading remaining body
           while ((int)body.size() < content_length){
              char temp[1024];
              int n = read(fd , temp,sizeof(temp));
              if (n <= 0) break;
              body.append(temp,n);
           }

           req_forwarding(fd,method,path,body);
           close(fd);
        }
        
    }
    
  }
  
}